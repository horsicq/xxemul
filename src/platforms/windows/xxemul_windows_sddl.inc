/* Security descriptors and SIDs as text. The accepted forms, the error codes and the text
 * that comes back are those measured on Windows 11 (tests/windows_output/security_text.c).
 * Conditional and resource attribute entries stop the program. */

typedef struct {
    char alias[3];
    uint32_t value;
} win_sddl_name;

/* value: authority << 24 | count of sub-authorities << 16 | the last sub-authority.
 * Two sub-authorities start with 32 (BUILTIN). */
#define WIN_SDDL_SID(authority, count, last) ((uint32_t)(authority) << 24u | (uint32_t)(count) << 16u | (uint32_t)(last))
static const win_sddl_name win_sddl_sids[] = {
    {"AA", WIN_SDDL_SID(5, 2, 579)}, {"AN", WIN_SDDL_SID(5, 1, 7)}, {"AO", WIN_SDDL_SID(5, 2, 548)}, {"AS", WIN_SDDL_SID(18, 1, 1)},
    {"AU", WIN_SDDL_SID(5, 1, 11)}, {"BA", WIN_SDDL_SID(5, 2, 544)}, {"BG", WIN_SDDL_SID(5, 2, 546)}, {"BO", WIN_SDDL_SID(5, 2, 551)},
    {"BU", WIN_SDDL_SID(5, 2, 545)}, {"CD", WIN_SDDL_SID(5, 2, 574)}, {"CG", WIN_SDDL_SID(3, 1, 1)}, {"CO", WIN_SDDL_SID(3, 1, 0)},
    {"CY", WIN_SDDL_SID(5, 2, 569)}, {"ED", WIN_SDDL_SID(5, 1, 9)}, {"ER", WIN_SDDL_SID(5, 2, 573)}, {"ES", WIN_SDDL_SID(5, 2, 576)},
    {"HA", WIN_SDDL_SID(5, 2, 578)}, {"HI", WIN_SDDL_SID(16, 1, 12288)}, {"HO", WIN_SDDL_SID(5, 2, 584)}, {"IS", WIN_SDDL_SID(5, 2, 568)},
    {"IU", WIN_SDDL_SID(5, 1, 4)}, {"LS", WIN_SDDL_SID(5, 1, 19)}, {"LU", WIN_SDDL_SID(5, 2, 559)}, {"LW", WIN_SDDL_SID(16, 1, 4096)},
    {"ME", WIN_SDDL_SID(16, 1, 8192)}, {"MP", WIN_SDDL_SID(16, 1, 8448)}, {"MS", WIN_SDDL_SID(5, 2, 577)}, {"MU", WIN_SDDL_SID(5, 2, 558)},
    {"NO", WIN_SDDL_SID(5, 2, 556)}, {"NS", WIN_SDDL_SID(5, 1, 20)}, {"NU", WIN_SDDL_SID(5, 1, 2)}, {"OW", WIN_SDDL_SID(3, 1, 4)},
    {"PO", WIN_SDDL_SID(5, 2, 550)}, {"PS", WIN_SDDL_SID(5, 1, 10)}, {"PU", WIN_SDDL_SID(5, 2, 547)}, {"RA", WIN_SDDL_SID(5, 2, 575)},
    {"RC", WIN_SDDL_SID(5, 1, 12)}, {"RD", WIN_SDDL_SID(5, 2, 555)}, {"RE", WIN_SDDL_SID(5, 2, 552)}, {"RM", WIN_SDDL_SID(5, 2, 580)},
    {"RU", WIN_SDDL_SID(5, 2, 554)}, {"SH", WIN_SDDL_SID(5, 2, 585)}, {"SI", WIN_SDDL_SID(16, 1, 16384)}, {"SO", WIN_SDDL_SID(5, 2, 549)},
    {"SS", WIN_SDDL_SID(18, 1, 2)}, {"SU", WIN_SDDL_SID(5, 1, 6)}, {"SY", WIN_SDDL_SID(5, 1, 18)}, {"WD", WIN_SDDL_SID(1, 1, 0)},
    {"WR", WIN_SDDL_SID(5, 1, 33)}
};
/* Other shapes: all application packages and user mode drivers. */
static const uint8_t win_sddl_sid_ac[] = {1u, 2u, 0u, 0u, 0u, 0u, 0u, 15u, 2u, 0u, 0u, 0u, 1u, 0u, 0u, 0u};
static const uint8_t win_sddl_sid_ud[] = {1u, 6u, 0u, 0u, 0u, 0u, 0u, 5u, 84u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
                                          0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};

/* Names of single bits, in the order in which Windows prints them. */
static const win_sddl_name win_sddl_bits[] = {
    {"CC", 0x1u}, {"DC", 0x2u}, {"LC", 0x4u}, {"SW", 0x8u}, {"RP", 0x10u}, {"WP", 0x20u}, {"DT", 0x40u}, {"LO", 0x80u}, {"CR", 0x100u},
    {"SD", 0x10000u}, {"RC", 0x20000u}, {"WD", 0x40000u}, {"WO", 0x80000u},
    {"GA", 0x10000000u}, {"GX", 0x20000000u}, {"GW", 0x40000000u}, {"GR", 0x80000000u}
};
static const win_sddl_name win_sddl_sets[] = {
    {"FA", 0x1f01ffu}, {"FR", 0x120089u}, {"FW", 0x120116u}, {"FX", 0x1200a0u}, {"KA", 0xf003fu}, {"KR", 0x20019u}, {"KW", 0x20006u}, {"KX", 0x20019u}
};
static const win_sddl_name win_sddl_label_bits[] = {{"NW", 1u}, {"NR", 2u}, {"NX", 4u}};
static const win_sddl_name win_sddl_flags[] = {
    {"OI", 0x01u}, {"CI", 0x02u}, {"NP", 0x04u}, {"IO", 0x08u}, {"ID", 0x10u}, {"CR", 0x20u}, {"SA", 0x40u}, {"FA", 0x80u}
};
#define WIN_SDDL_COUNT(list) (sizeof(list) / sizeof((list)[0]))
#define WIN_SDDL_UNSUPPORTED UINT32_MAX
#define WIN_SDDL_MAX_SID (8u + 255u * 4u)

static int win_sddl_same(const char *text, const char *name, size_t length)
{
    for (size_t i = 0u; i < length; ++i) {
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        if (ch != name[i]) return 0;
    }
    return 1;
}

static const win_sddl_name *win_sddl_find(const win_sddl_name *list, size_t count, const char *text, size_t length)
{
    for (size_t i = 0u; length >= 2u && i < count; ++i)
        if (win_sddl_same(text, list[i].alias, 2u)) return &list[i];
    return NULL;
}

/* strtoul with base 0 or 10 and hexadecimal: too large values become the limit. */
static int win_sddl_number(const char **cursor, const char *end, int octal, uint64_t limit, uint64_t *value)
{
    const char *at = *cursor;
    unsigned base = 10u;
    uint64_t result = 0u;
    int digits = 0;
    if (at + 2 < end && at[0] == '0' && (at[1] == 'x' || at[1] == 'X') &&
        ((at[2] >= '0' && at[2] <= '9') || (at[2] >= 'a' && at[2] <= 'f') || (at[2] >= 'A' && at[2] <= 'F'))) {
        base = 16u;
        at += 2;
    } else if (octal && at < end && *at == '0') base = 8u;
    for (; at < end; ++at, digits = 1) {
        unsigned digit = *at >= '0' && *at <= '9' ? (unsigned)(*at - '0') : *at >= 'a' && *at <= 'f' ? (unsigned)(*at - 'a') + 10u :
                         *at >= 'A' && *at <= 'F' ? (unsigned)(*at - 'A') + 10u : 16u;
        if (digit >= base) break;
        result = result > (limit - digit) / base ? limit : result * base + digit;
    }
    if (!digits) return 0;
    *value = result;
    *cursor = at;
    return 1;
}

static size_t win_sddl_put_sid(uint8_t *sid, uint8_t authority, const uint32_t *values, uint8_t count)
{
    memset(sid, 0, 8u);
    sid[0] = 1u;
    sid[1] = count;
    sid[7] = authority;
    for (size_t i = 0u; i < count; ++i) win_put32(sid + 8u + 4u * i, values[i]);
    return 8u + 4u * (size_t)count;
}

/* The accounts of this computer share its identifier with the modeled user. */
static size_t win_sddl_local_sid(uint8_t *sid, uint32_t account)
{
    memcpy(sid, win_guest_account_sid, sizeof(win_guest_account_sid));
    win_put32(sid + sizeof(win_guest_account_sid) - 4u, account);
    return sizeof(win_guest_account_sid);
}

static size_t win_sddl_alias_sid(const char *text, size_t length, uint8_t *sid)
{
    const win_sddl_name *name;
    if (length < 2u) return 0u;
    if (win_sddl_same(text, "LA", 2u)) return win_sddl_local_sid(sid, 500u);
    if (win_sddl_same(text, "LG", 2u)) return win_sddl_local_sid(sid, 501u);
    if (win_sddl_same(text, "AC", 2u)) return (size_t)(memcpy(sid, win_sddl_sid_ac, sizeof(win_sddl_sid_ac)), sizeof(win_sddl_sid_ac));
    if (win_sddl_same(text, "UD", 2u)) return (size_t)(memcpy(sid, win_sddl_sid_ud, sizeof(win_sddl_sid_ud)), sizeof(win_sddl_sid_ud));
    name = win_sddl_find(win_sddl_sids, WIN_SDDL_COUNT(win_sddl_sids), text, length);
    if (!name) return 0u;
    const uint8_t count = (uint8_t)(name->value >> 16u);
    const uint32_t values[2] = {count == 2u ? 32u : name->value & 0xffffu, name->value & 0xffffu};
    return win_sddl_put_sid(sid, (uint8_t)(name->value >> 24u), values, count);
}

/* The whole text must be a SID: S-revision-authority-value... Returns the size, 0 when it is not. */
static size_t win_sddl_numeric_sid(const char *text, size_t length, uint8_t *sid)
{
    const char *at = text + 2, *end = text + length;
    uint64_t value;
    size_t count = 0u;
    if (length < 2u || (text[0] != 'S' && text[0] != 's') || text[1] != '-') return 0u;
    if (!win_sddl_number(&at, end, 0, 256u, &value) || value > 255u || at == end || *at++ != '-') return 0u;
    sid[0] = (uint8_t)value;
    if (!win_sddl_number(&at, end, 0, UINT64_C(1) << 48u, &value) || value >> 48u) return 0u;
    for (size_t i = 0u; i < 6u; ++i) sid[2u + i] = (uint8_t)(value >> (8u * (5u - i)));
    while (at < end) {
        if (*at++ != '-' || count == 255u || !win_sddl_number(&at, end, 0, UINT32_MAX, &value)) return 0u;
        win_put32(sid + 8u + 4u * count++, (uint32_t)value);
    }
    sid[1] = (uint8_t)count;
    return count ? 8u + 4u * count : 0u;
}

typedef struct {
    uint8_t *data;
    size_t used, spare; /* Windows leaves unused bytes after the entries. */
    uint16_t entries;
    uint8_t revision;
    uint8_t present; /* 1: a list, 2: NO_ACCESS_CONTROL */
} win_sddl_list;

typedef struct {
    uint8_t owner[WIN_SDDL_MAX_SID], group[WIN_SDDL_MAX_SID];
    size_t owner_size, group_size;
    win_sddl_list dacl, sacl;
    uint16_t control;
} win_sddl_descriptor;

static void win_sddl_trim(const char **text, size_t *length)
{
    while (*length && **text == ' ') ++*text, --*length;
}

static int win_sddl_blank(const char *text, size_t length)
{
    win_sddl_trim(&text, &length);
    return length == 0u;
}

static int win_sddl_read_mask(const char *text, size_t length, const win_sddl_name *bits, size_t count, int sets, uint32_t *mask)
{
    const char *at = text, *end = text + length;
    *mask = 0u;
    while (at < end) {
        uint64_t value;
        const win_sddl_name *name;
        while (at < end && *at == ' ') ++at;
        const char sign = at < end && (*at == '-' || *at == '+') ? *at : 0;
        const char *digits = at + (sign != 0);
        if (win_sddl_number(&digits, end, 1, UINT32_MAX, &value)) {
            *mask |= sign == '-' ? 0u - (uint32_t)value : (uint32_t)value;
            at = digits;
            continue;
        }
        name = win_sddl_find(bits, count, at, (size_t)(end - at));
        if (!name && sets) name = win_sddl_find(win_sddl_sets, WIN_SDDL_COUNT(win_sddl_sets), at, (size_t)(end - at));
        if (!name) return 0;
        *mask |= name->value;
        at += 2;
    }
    return 1;
}

static int win_sddl_read_guid(const char *text, size_t length, uint8_t *guid)
{
    static const uint8_t order[16] = {3u, 2u, 1u, 0u, 5u, 4u, 7u, 6u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u};
    size_t at = 0u;
    win_sddl_trim(&text, &length);
    if (length != 36u) return 0;
    for (size_t i = 0u; i < 16u; ++i) {
        unsigned value = 0u;
        if (i == 4u || i == 6u || i == 8u || i == 10u) if (text[at++] != '-') return 0;
        for (int half = 0; half < 2; ++half, ++at) {
            const char ch = text[at];
            if (ch >= '0' && ch <= '9') value = value * 16u + (unsigned)(ch - '0');
            else if (ch >= 'a' && ch <= 'f') value = value * 16u + (unsigned)(ch - 'a') + 10u;
            else if (ch >= 'A' && ch <= 'F') value = value * 16u + (unsigned)(ch - 'A') + 10u;
            else return 0;
        }
        guid[order[i]] = (uint8_t)value;
    }
    return 1;
}

/* One entry without its parentheses. Returns the Windows error, 0 on success. */
static uint32_t win_sddl_read_ace(win_sddl_list *list, const char *text, size_t length, int sacl)
{
    /* dacl, sacl: the error of a type in that list, 1 when it is checked after the rights. */
    static const struct { char name[3]; uint8_t type, label, object, condition; uint16_t dacl, sacl; } types[] = {
        {"A", 0u, 0u, 0u, 0u, 0u, 1804u}, {"D", 1u, 0u, 0u, 0u, 0u, 1804u}, {"OA", 5u, 0u, 1u, 0u, 0u, 1804u}, {"OD", 6u, 0u, 1u, 0u, 0u, 1804u},
        {"AU", 2u, 0u, 0u, 0u, 1336u, 0u}, {"OU", 7u, 0u, 1u, 0u, 1804u, 0u}, {"AL", 3u, 0u, 0u, 0u, 1336u, 1u}, {"OL", 8u, 0u, 1u, 0u, 1804u, 1u},
        {"ML", 0x11u, 1u, 0u, 0u, 1804u, 0u}, {"SP", 0x13u, 0u, 0u, 0u, 1804u, 0u}, {"TL", 0x14u, 0u, 0u, 0u, 1804u, 1u}, {"FL", 0x15u, 0u, 0u, 1u, 1804u, 1336u},
        {"RA", 0x12u, 0u, 0u, 1u, 1804u, 1336u}, {"XA", 9u, 0u, 0u, 1u, 1336u, 1804u}, {"XD", 10u, 0u, 0u, 1u, 1336u, 1804u},
        {"XU", 13u, 0u, 0u, 1u, 1804u, 1336u}, {"ZA", 11u, 0u, 0u, 1u, 1336u, 1804u}
    };
    const char *field[7];
    size_t size[7], count = 0u, start = 0u, kind, sid_size, head;
    uint8_t sid[WIN_SDDL_MAX_SID], guids[32], flags = 0u;
    uint32_t mask, objects = 0u;
    for (size_t i = 0u; i <= length && count < 7u; ++i)
        if (i == length || (text[i] == ';' && count < 6u)) {
            field[count] = text + start;
            size[count++] = i - start;
            start = i + 1u;
        }
    if (count < 6u) return 87u;
    for (size_t i = 0u; i < count; ++i) win_sddl_trim(&field[i], &size[i]);
    for (kind = 0u; kind < WIN_SDDL_COUNT(types); ++kind) {
        const size_t name = strlen(types[kind].name);
        if (size[0] < name || !win_sddl_same(field[0], types[kind].name, name)) continue;
        if (size[0] == name) break;
        if (win_sddl_blank(field[0] + name, size[0] - name)) return 1336u;
    }
    if (kind == WIN_SDDL_COUNT(types)) return 1804u; /* ERROR_INVALID_DATATYPE */
    if (types[kind].condition && count == 7u) return WIN_SDDL_UNSUPPORTED;
    const uint16_t misplaced = sacl ? types[kind].sacl : types[kind].dacl;
    if (misplaced > 1u) return misplaced;
    if (count != 6u) return 87u;
    for (size_t i = 0u; i < size[1]; i += 2u) {
        const win_sddl_name *name = win_sddl_find(win_sddl_flags, WIN_SDDL_COUNT(win_sddl_flags), field[1] + i, size[1] - i);
        const int audit = types[kind].type == 2u || types[kind].type == 3u || types[kind].type == 7u || types[kind].type == 8u, access = !sacl;
        if (!name || (name->value >= 0x40u && !audit) || (name->value == 0x20u && !access)) return 1004u; /* ERROR_INVALID_FLAGS */
        flags |= (uint8_t)name->value;
    }
    if (types[kind].label) {
        if (!win_sddl_read_mask(field[2], size[2], win_sddl_label_bits, WIN_SDDL_COUNT(win_sddl_label_bits), 0, &mask)) return 1336u;
    } else if (!win_sddl_read_mask(field[2], size[2], win_sddl_bits, WIN_SDDL_COUNT(win_sddl_bits), 1, &mask)) return 1336u;
    for (size_t i = 0u; i < 2u; ++i) {
        if (!size[3u + i]) continue;
        if (!types[kind].object) return 1336u;
        if (!win_sddl_read_guid(field[3u + i], size[3u + i], guids + 16u * (objects != 0u))) return 1705u; /* RPC_S_INVALID_STRING_UUID */
        objects |= 1u << i;
    }
    if (!size[5]) return 1332u; /* ERROR_NONE_MAPPED */
    if (size[5] >= 2u && field[5][1] == '-') {
        sid_size = win_sddl_numeric_sid(field[5], size[5], sid);
        if (!sid_size || sid[0] != 1u || sid[1] > 15u) return 1337u;
    } else {
        sid_size = win_sddl_alias_sid(field[5], size[5], sid);
        if (!sid_size) return 1337u;
        if (!win_sddl_blank(field[5] + 2, size[5] - 2u)) return 1336u;
    }
    if (types[kind].type == 0x14u && sid[7] == 19u) return WIN_SDDL_UNSUPPORTED;
    if (misplaced || (types[kind].label && (mask > 7u || sid[7] != 16u)) || (types[kind].type == 0x13u && (mask || sid[7] != 17u))) return 87u;
    /* Without object types the entry becomes a plain one in the space of an object entry. */
    head = objects ? 12u + 16u * ((objects & 1u) + (objects >> 1u)) : 8u;
    if (types[kind].object) list->revision = 4u; /* ACL_REVISION_DS */
    if (list->used + list->spare + head + sid_size > UINT16_MAX - 12u) return 1336u;
    uint8_t *grown = (uint8_t *)realloc(list->data, list->used + head + sid_size);
    if (!grown) return 8u;
    list->data = grown;
    grown += list->used;
    grown[0] = (uint8_t)(types[kind].object && !objects ? types[kind].type - 5u : types[kind].type);
    if (types[kind].object && !objects) list->spare += 4u;
    grown[1] = flags;
    win_put16(grown + 2u, (uint16_t)(head + sid_size));
    win_put32(grown + 4u, mask);
    if (objects) {
        win_put32(grown + 8u, objects);
        memcpy(grown + 12u, guids, head - 12u);
    }
    memcpy(grown + head, sid, sid_size);
    list->used += head + sid_size;
    ++list->entries;
    return 0u;
}

static uint32_t win_sddl_read_list(win_sddl_list *list, const char *text, size_t length, int sacl, uint16_t *control)
{
    static const char none[] = "NO_ACCESS_CONTROL";
    const char *at = text, *end = text + length;
    int first = 1;
    list->present = 1u;
    list->revision = 2u;
    *control |= sacl ? 0x0010u : 0x0004u;
    for (;;) {
        while (at < end && *at == ' ') ++at;
        const size_t left = (size_t)(end - at);
        if (!left || *at == '(') break;
        if (left >= sizeof(none) - 1u && win_sddl_same(at, none, sizeof(none) - 1u)) {
            list->present = 2u;
            return win_sddl_blank(at + sizeof(none) - 1u, left - (sizeof(none) - 1u)) ? 0u : 87u;
        }
        if (left >= 2u && win_sddl_same(at, "AI", 2u)) { *control |= sacl ? 0x0800u : 0x0400u; at += 2; }
        else if (left >= 2u && win_sddl_same(at, "AR", 2u)) { *control |= sacl ? 0x0200u : 0x0100u; at += 2; }
        else if (win_sddl_same(at, "P", 1u)) { *control |= sacl ? 0x2000u : 0x1000u; ++at; }
        else if (memchr(at, ')', left)) break; /* The first parenthesis may be missing. */
        else return 87u;
    }
    while (at < end) {
        int opened = 0;
        uint32_t error;
        /* Later entries may be separated by anything from this set. */
        while (at < end && (first ? !opened && *at == '(' : *at == '(' || *at == ')' || *at == ' ')) opened |= *at++ == '(';
        const char *close = (const char *)memchr(at, ')', (size_t)(end - at));
        if (at == end) break;
        if (!close) return opened ? 1336u : 0u; /* ERROR_INVALID_ACL */
        error = win_sddl_read_ace(list, at, (size_t)(close - at), sacl);
        if (error) return error;
        at = close + 1;
        first = 0;
    }
    return 0u;
}

static uint32_t win_sddl_read(const char *text, win_sddl_descriptor *out)
{
    const char *at = text, *end = text + strlen(text);
    out->control = 0x8000u; /* SE_SELF_RELATIVE */
    for (;;) {
        uint32_t error;
        int quoted = 0;
        while (*at == ' ') ++at;
        if (!*at) return 0u;
        const char section = *at;
        if (!strchr("OGDS", section) || at[1] != ':') return 87u;
        at += 2;
        /* A section ends before the letter of the next colon. */
        const char *next = at;
        while (next < end && (quoted || *next != ':')) quoted ^= *next++ == '"';
        const char *stop = next < end && next > at ? next - 1 : next;
        if (section == 'O' || section == 'G') {
            uint8_t *sid = section == 'O' ? out->owner : out->group;
            size_t *size = section == 'O' ? &out->owner_size : &out->group_size;
            if (*size) return 87u;
            if (!*at) return 1332u;
            if (at[1] == '-') {
                *size = win_sddl_numeric_sid(at, (size_t)(stop - at), sid);
                if (*size && (sid[0] != 1u || sid[1] > 15u)) *size = 0u;
                at = stop;
            } else {
                *size = win_sddl_alias_sid(at, (size_t)(end - at), sid);
                at += 2;
            }
            if (!*size) return 1337u; /* ERROR_INVALID_SID */
            continue;
        }
        win_sddl_list *list = section == 'D' ? &out->dacl : &out->sacl;
        if (list->present) return 87u;
        error = win_sddl_read_list(list, at, (size_t)(stop - at), section == 'S', &out->control);
        if (error) return error;
        at = stop;
    }
}

/* The text of a guest string argument, allocated. *status tells why there is none. */
static char *win_sddl_guest_text(xxemul_windows *process, uint64_t address, int wide, xxemul_status *status)
{
    const size_t capacity = 0x10000u;
    char *text = (char *)malloc(capacity);
    *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!text) return NULL;
    *status = XXEMUL_STATUS_OK;
    if (win_guest_string(process, address, text, capacity, wide)) return text;
    free(text);
    /* Text that is too long or not ASCII is not modeled. */
    *status = xxemul_windows_memory_access(process, address, wide ? 2u : 1u, 0u, 0) ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_ADDRESS_FAULT;
    return NULL;
}

static xxemul_status win_sddl_return_block(xxemul_windows *process, const void *data, size_t size, uint64_t out, uint64_t *result)
{
    const uint64_t block = win_heap_alloc(process, size);
    *result = 0u;
    if (!block) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_write(process, block, data, size) || !win_store(process, out, win_word_size(process->emulator), block)) {
        win_allocation_release(process, win_find_allocation(process, block));
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_sddl_return_text(xxemul_windows *process, const char *text, int wide, uint64_t out, uint64_t *result)
{
    const size_t size = strlen(text) + 1u;
    xxemul_status status;
    uint8_t *units;
    if (!wide) return win_sddl_return_block(process, text, size, out, result);
    units = (uint8_t *)malloc(size * 2u);
    if (!units) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (size_t i = 0u; i < size; ++i) win_put16(units + 2u * i, (uint8_t)text[i]);
    status = win_sddl_return_block(process, units, size * 2u, out, result);
    free(units);
    return status;
}

static size_t win_sddl_put_list(uint8_t *out, const win_sddl_list *list)
{
    memset(out, 0, 8u);
    out[0] = list->revision;
    win_put16(out + 2u, (uint16_t)(8u + list->used + list->spare));
    win_put16(out + 4u, list->entries);
    if (list->used) memcpy(out + 8u, list->data, list->used);
    return 8u + list->used + list->spare;
}

/* ConvertStringSecurityDescriptorToSecurityDescriptor */
static xxemul_status win_security_from_sddl(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    xxemul_status status;
    win_sddl_descriptor *parsed = NULL;
    uint8_t *out = NULL;
    char *text;
    uint32_t error;
    size_t size = 20u;
    *result = 0u;
    if (!arg[0] || !arg[2] || (uint32_t)arg[1] != 1u) {
        process->last_error = !arg[0] || !arg[2] ? 87u : 1305u; /* ERROR_UNKNOWN_REVISION */
        return XXEMUL_STATUS_OK;
    }
    text = win_sddl_guest_text(process, arg[0], wide, &status);
    if (!text) return status;
    parsed = (win_sddl_descriptor *)calloc(1u, sizeof(*parsed));
    if (!parsed) {
        free(text);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    error = win_sddl_read(text, parsed);
    if (!error) {
        out = (uint8_t *)calloc(1u, 20u + 2u * 0x10000u + sizeof(parsed->owner) + sizeof(parsed->group));
        if (!out) error = 8u;
    }
    if (error) {
        if (error == WIN_SDDL_UNSUPPORTED) status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        else process->last_error = error;
        goto done;
    }
    out[0] = 1u;
    win_put16(out + 2u, parsed->control);
    if (parsed->sacl.present == 1u) {
        win_put32(out + 12u, (uint32_t)size);
        size += win_sddl_put_list(out + size, &parsed->sacl);
    }
    if (parsed->dacl.present == 1u) {
        win_put32(out + 16u, (uint32_t)size);
        size += win_sddl_put_list(out + size, &parsed->dacl);
    }
    if (parsed->owner_size) {
        win_put32(out + 4u, (uint32_t)size);
        memcpy(out + size, parsed->owner, parsed->owner_size);
        size += parsed->owner_size;
    }
    if (parsed->group_size) {
        win_put32(out + 8u, (uint32_t)size);
        memcpy(out + size, parsed->group, parsed->group_size);
        size += parsed->group_size;
    }
    if (arg[3] && !win_store(process, arg[3], 4u, (uint32_t)size)) status = XXEMUL_STATUS_ADDRESS_FAULT;
    else status = win_sddl_return_block(process, out, size, arg[2], result);
done:
    free(parsed->dacl.data);
    free(parsed->sacl.data);
    free(parsed);
    free(out);
    free(text);
    return status;
}

/* ConvertStringSidToSid takes more than a descriptor does: any revision and number of values. */
static xxemul_status win_security_sid_from_text(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    uint8_t sid[WIN_SDDL_MAX_SID];
    xxemul_status status;
    size_t size;
    char *text;
    *result = 0u;
    if (!arg[0] || !arg[1]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    text = win_sddl_guest_text(process, arg[0], wide, &status);
    if (!text) return status;
    size = strlen(text) == 2u ? win_sddl_alias_sid(text, 2u, sid) : win_sddl_numeric_sid(text, strlen(text), sid);
    free(text);
    if (size) return win_sddl_return_block(process, sid, size, arg[1], result);
    process->last_error = 1337u;
    return XXEMUL_STATUS_OK;
}

typedef struct {
    char *text;
    size_t used, capacity;
    size_t spare; /* The length that Windows reports includes reserved characters, for ANSI also the final zero. */
    int failed;
} win_sddl_text;

static void win_sddl_add(win_sddl_text *out, const char *text)
{
    const size_t length = strlen(text);
    if (out->failed) return;
    if (out->used + length + 1u > out->capacity) {
        const size_t capacity = (out->used + length + 1u) * 2u + 256u;
        char *grown = (char *)realloc(out->text, capacity);
        if (!grown) {
            out->failed = 1;
            return;
        }
        out->text = grown;
        out->capacity = capacity;
    }
    memcpy(out->text + out->used, text, length + 1u);
    out->used += length;
}

static void win_sddl_numeric_text(win_sddl_text *out, const uint8_t *sid)
{
    char part[40];
    uint64_t authority = 0u;
    for (size_t i = 2u; i < 8u; ++i) authority = authority << 8u | sid[i];
    snprintf(part, sizeof(part), authority > UINT32_MAX ? "S-1-0x%" PRIX64 : "S-1-%" PRIu64, authority);
    win_sddl_add(out, part);
    for (size_t i = 0u; i < sid[1]; ++i) {
        snprintf(part, sizeof(part), "-%" PRIu32, win_le32(sid + 8u + 4u * i));
        win_sddl_add(out, part);
    }
}

static void win_sddl_sid_name(win_sddl_text *out, const uint8_t *sid)
{
    static const char others[][3] = {"LA", "LG", "AC", "UD"};
    uint8_t known[WIN_SDDL_MAX_SID];
    const size_t size = 8u + 4u * (size_t)sid[1];
    for (size_t i = 0u; i < WIN_SDDL_COUNT(win_sddl_sids) + WIN_SDDL_COUNT(others); ++i) {
        const char *name = i < WIN_SDDL_COUNT(win_sddl_sids) ? win_sddl_sids[i].alias : others[i - WIN_SDDL_COUNT(win_sddl_sids)];
        if (win_sddl_alias_sid(name, 2u, known) == size && !memcmp(known, sid, size)) {
            win_sddl_add(out, name);
            return;
        }
    }
    win_sddl_numeric_text(out, sid);
}

static void win_sddl_mask_text(win_sddl_text *out, uint32_t mask, const win_sddl_name *bits, size_t count, int sets)
{
    uint32_t known = 0u;
    for (size_t i = 0u; sets && i < WIN_SDDL_COUNT(win_sddl_sets); ++i)
        if (win_sddl_sets[i].value == mask) {
            win_sddl_add(out, win_sddl_sets[i].alias);
            return;
        }
    for (size_t i = 0u; i < count; ++i) known |= bits[i].value;
    if (mask & ~known) {
        char number[16];
        snprintf(number, sizeof(number), "0x%" PRIx32, mask);
        win_sddl_add(out, number);
        out->spare += 10u - strlen(number);
        return;
    }
    for (size_t i = 0u; i < count; ++i) if (mask & bits[i].value) win_sddl_add(out, bits[i].alias);
}

static void win_sddl_guid_text(win_sddl_text *out, const uint8_t *guid)
{
    char text[40];
    snprintf(text, sizeof(text), "%08" PRIx32 "-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", win_le32(guid), win_le16(guid + 4u), win_le16(guid + 6u),
             guid[8], guid[9], guid[10], guid[11], guid[12], guid[13], guid[14], guid[15]);
    win_sddl_add(out, text);
}

/* Returns the Windows error, 0 on success. */
static uint32_t win_sddl_ace_text(win_sddl_text *out, const uint8_t *ace, size_t size, int sacl, uint32_t information)
{
    const uint8_t type = ace[0];
    const int object = type >= 5u && type <= 7u, audit = type == 2u || type == 7u, label = type == 0x11u;
    const uint32_t objects = object && size >= 12u ? win_le32(ace + 8u) & 3u : 0u;
    const size_t head = object ? 12u + 16u * ((objects & 1u) + (objects >> 1u)) : 8u;
    if (type >= 9u && type <= 16u) return WIN_SDDL_UNSUPPORTED; /* Callback entries carry conditions. */
    if (sacl) {
        if (type == 0x12u || type == 0x13u) return 0u; /* Attribute and policy entries are requested separately. */
        if (!audit && !label) return type > 0x13u ? WIN_SDDL_UNSUPPORTED : 1336u;
        if (!(information & (label ? 0x10u : 0x8u))) return 0u;
    } else if (type > 1u && type != 5u && type != 6u) return 1336u;
    if (size < head + 8u || ace[head] != 1u || ace[head + 1u] > 15u || size < head + 8u + 4u * (size_t)ace[head + 1u]) return 1336u;
    /* An object entry without object types is printed as a plain one. */
    win_sddl_add(out, "(");
    ++out->spare;
    if (objects) win_sddl_add(out, "O");
    win_sddl_add(out, label ? "ML" : audit ? objects ? "U" : "AU" : type == 1u || type == 6u ? "D" : "A");
    win_sddl_add(out, ";");
    for (size_t i = 0u; i < WIN_SDDL_COUNT(win_sddl_flags); ++i) {
        const uint32_t bit = win_sddl_flags[i].value;
        if ((ace[1] & bit) && (bit < 0x20u || (bit == 0x20u ? !sacl : audit))) win_sddl_add(out, win_sddl_flags[i].alias);
    }
    win_sddl_add(out, ";");
    if (label) win_sddl_mask_text(out, win_le32(ace + 4u), win_sddl_label_bits, WIN_SDDL_COUNT(win_sddl_label_bits), 0);
    else win_sddl_mask_text(out, win_le32(ace + 4u), win_sddl_bits, WIN_SDDL_COUNT(win_sddl_bits), 1);
    win_sddl_add(out, ";");
    if (objects & 1u) win_sddl_guid_text(out, ace + 12u);
    win_sddl_add(out, ";");
    if (objects & 2u) win_sddl_guid_text(out, ace + 12u + 16u * (objects & 1u));
    win_sddl_add(out, ";");
    win_sddl_sid_name(out, ace + head);
    win_sddl_add(out, ")");
    return 0u;
}

typedef enum { WIN_SD_OWNER, WIN_SD_GROUP, WIN_SD_SACL, WIN_SD_DACL } win_sd_part;

/* The address of a part of a guest descriptor, 0 when it has none. */
static int win_security_part(xxemul_windows *process, uint64_t descriptor, uint16_t control, win_sd_part part, uint64_t *address)
{
    const uint8_t width = win_word_size(process->emulator);
    *address = 0u;
    if ((part == WIN_SD_SACL && !(control & 0x0010u)) || (part == WIN_SD_DACL && !(control & 0x0004u))) return 1;
    if (control & 0x8000u) {
        uint64_t offset;
        if (!win_load(process, descriptor + 4u + 4u * (unsigned)part, 4u, &offset)) return 0;
        if (offset) *address = descriptor + offset;
        return 1;
    }
    return win_load(process, descriptor + (1u + (unsigned)part) * (uint64_t)width, width, address);
}

static int win_security_read_sid(xxemul_windows *process, uint64_t address, uint8_t *sid)
{
    return win_read(process, address, sid, 8u) && win_read(process, address + 8u, sid + 8u, 4u * (size_t)sid[1]);
}

/* ConvertSecurityDescriptorToStringSecurityDescriptor */
static xxemul_status win_security_to_sddl(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    const uint32_t information = (uint32_t)arg[2];
    win_sddl_text out = {0};
    uint8_t header[4], sid[WIN_SDDL_MAX_SID], *list = NULL;
    xxemul_status status = XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t error = 0u;
    uint16_t control = 0u;
    *result = 0u;
    if ((uint32_t)arg[1] != 1u) error = 1305u;
    else if (!arg[3]) error = 87u;
    else if (arg[0]) {
        if (!win_read(process, arg[0], header, sizeof(header))) return status;
        if (header[0] != 1u) error = 1305u;
        control = win_le16(header + 2u);
    }
    win_sddl_add(&out, "");
    for (unsigned i = 0u; !error && arg[0] && i < 4u; ++i) {
        static const struct { win_sd_part part; uint32_t wanted; char name[3]; } parts[] = {
            {WIN_SD_OWNER, 1u, "O:"}, {WIN_SD_GROUP, 2u, "G:"}, {WIN_SD_DACL, 4u, "D:"}, {WIN_SD_SACL, 0x18u, "S:"}};
        const int sacl = parts[i].part == WIN_SD_SACL;
        uint64_t address;
        if (sacl && (information & ~UINT32_C(0xf000001f)) && (control & 0x0010u)) {
            error = WIN_SDDL_UNSUPPORTED; /* Attribute, scope, trust label and backup requests. */
            break;
        }
        if (!(information & parts[i].wanted)) continue;
        if (!win_security_part(process, arg[0], control, parts[i].part, &address)) goto done;
        if (i < 2u) {
            if (!address) continue;
            if (!win_security_read_sid(process, address, sid)) goto done;
            if (sid[0] != 1u || sid[1] > 15u) {
                error = 1337u;
                break;
            }
            win_sddl_add(&out, parts[i].name);
            win_sddl_sid_name(&out, sid);
            continue;
        }
        if (!(control & (sacl ? 0x0010u : 0x0004u))) continue;
        win_sddl_add(&out, parts[i].name);
        if (control & (sacl ? 0x2000u : 0x1000u)) win_sddl_add(&out, "P");
        if (control & (sacl ? 0x0200u : 0x0100u)) win_sddl_add(&out, "AR");
        if (control & (sacl ? 0x0800u : 0x0400u)) win_sddl_add(&out, "AI");
        if (!address) {
            win_sddl_add(&out, "NO_ACCESS_CONTROL");
            ++out.spare;
            continue;
        }
        uint8_t acl[8];
        if (!win_read(process, address, acl, sizeof(acl))) goto done;
        const size_t size = win_le16(acl + 2u);
        free(list);
        list = (uint8_t *)malloc(size + 1u);
        if (!list) {
            error = 8u;
            break;
        }
        if (!win_read(process, address, list, size)) goto done;
        size_t at = 8u;
        for (uint16_t n = win_le16(acl + 4u); n && !error; --n) {
            const size_t ace = at + 4u <= size ? win_le16(list + at + 2u) : 0u;
            if (ace < 8u || ace > size - at) error = 1336u;
            else error = win_sddl_ace_text(&out, list + at, ace, sacl, information);
            at += ace;
        }
    }
    if (error == WIN_SDDL_UNSUPPORTED) {
        status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        goto done;
    }
    if (out.failed) error = 8u;
    if (error) process->last_error = error;
    else if (arg[4] && !win_store(process, arg[4], 4u, (uint32_t)(out.used + out.spare + (wide ? 0u : 1u)))) goto done;
    else {
        status = win_sddl_return_text(process, out.text, wide, arg[3], result);
        goto done;
    }
    status = XXEMUL_STATUS_OK;
done:
    free(list);
    free(out.text);
    return status;
}

static xxemul_status win_security_sid_to_text(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    uint8_t sid[WIN_SDDL_MAX_SID];
    win_sddl_text out = {0};
    xxemul_status status = XXEMUL_STATUS_OK;
    *result = 0u;
    if (!arg[0] || !arg[1]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_security_read_sid(process, arg[0], sid)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (sid[0] != 1u || sid[1] > 15u) process->last_error = 1337u;
    else {
        win_sddl_numeric_text(&out, sid);
        if (out.failed) process->last_error = 8u;
        else status = win_sddl_return_text(process, out.text, wide, arg[1], result);
    }
    free(out.text);
    return status;
}

/* The functions that read or change one property of a SID, an ACL or a descriptor. */
static int win_security_query(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t header[8];
    uint64_t address;
    *status = XXEMUL_STATUS_OK;
    if (win_equal(name, "GetSidSubAuthorityCount") || win_equal(name, "GetSidIdentifierAuthority") || win_equal(name, "GetSidSubAuthority")) {
        *result = arg[0] + (win_equal(name, "GetSidSubAuthorityCount") ? 1u : win_equal(name, "GetSidIdentifierAuthority") ? 2u : 8u + 4u * (uint64_t)(uint32_t)arg[1]);
        return 1;
    }
    if (win_equal(name, "IsValidSid")) {
        *result = arg[0] && win_read(process, arg[0], header, 2u) && header[0] == 1u && header[1] <= 15u;
        return 1;
    }
    if (win_equal(name, "CopySid")) {
        uint8_t sid[WIN_SDDL_MAX_SID];
        *result = 0u;
        if (!win_security_read_sid(process, arg[2], sid)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else if ((uint32_t)arg[0] < 8u + 4u * (uint32_t)sid[1]) process->last_error = 122u; /* ERROR_INSUFFICIENT_BUFFER */
        else if (!win_write(process, arg[1], sid, 8u + 4u * (size_t)sid[1])) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 1u;
        return 1;
    }
    if (win_equal(name, "GetAce")) {
        *result = 0u;
        if (!win_read(process, arg[0], header, 8u)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        const uint64_t end = arg[0] + win_le16(header + 2u);
        uint32_t index = (uint32_t)arg[1];
        if (header[0] < 2u || header[0] > 4u || index >= win_le16(header + 4u)) {
            process->last_error = 87u;
            return 1;
        }
        for (address = arg[0] + 8u; address < end; address += win_le16(header + 2u)) {
            if (!index--) {
                if (!win_store(process, arg[2], width, address)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
                else *result = 1u;
                return 1;
            }
            if (!win_read(process, address, header, 4u)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (!win_le16(header + 2u)) break;
        }
        process->last_error = 87u;
        return 1;
    }
    if (!win_prefix(name, "GetSecurityDescriptor") && !win_equal(name, "SetSecurityDescriptorControl") && !win_equal(name, "IsValidSecurityDescriptor")) return 0;
    if (!win_read(process, arg[0], header, 4u)) {
        *result = 0u;
        if (!win_equal(name, "IsValidSecurityDescriptor")) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    const uint16_t control = win_le16(header + 2u);
    if (win_equal(name, "GetSecurityDescriptorControl")) {
        /* The revision is stored even when it is not known. */
        if (!win_store(process, arg[2], 4u, header[0]) || (header[0] == 1u && !win_store(process, arg[1], 2u, control))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        *result = header[0] == 1u;
        if (header[0] != 1u) process->last_error = 1305u;
        return 1;
    }
    if (win_equal(name, "SetSecurityDescriptorControl")) {
        const uint16_t mask = (uint16_t)arg[1], bits = (uint16_t)arg[2];
        *result = 0u;
        if ((mask & ~0x3fc0u) || (bits & ~mask)) process->last_error = 87u;
        else if (!win_store(process, arg[0] + 2u, 2u, (uint16_t)((control & ~mask) | bits))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 1u;
        return 1;
    }
    if (win_equal(name, "IsValidSecurityDescriptor") || win_equal(name, "GetSecurityDescriptorLength")) {
        uint64_t size = control & 0x8000u ? 20u : 5u * (uint64_t)width;
        int valid = header[0] == 1u;
        for (unsigned part = WIN_SD_OWNER; part <= WIN_SD_DACL; ++part) {
            if (!win_security_part(process, arg[0], control, (win_sd_part)part, &address) || (address && !win_read(process, address, header, 8u))) {
                *result = 0u;
                if (!win_equal(name, "IsValidSecurityDescriptor")) *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (!address) continue;
            if (part < WIN_SD_SACL) {
                valid &= header[0] == 1u && header[1] <= 15u;
                size += 8u + 4u * (uint64_t)header[1];
            } else {
                valid &= header[0] >= 2u && header[0] <= 4u && win_le16(header + 2u) >= 8u;
                size += (win_le16(header + 2u) + 3u) & ~UINT32_C(3);
            }
        }
        *result = win_equal(name, "GetSecurityDescriptorLength") ? size : (uint64_t)valid;
        return 1;
    }
    const int owner = win_equal(name, "GetSecurityDescriptorOwner"), group = win_equal(name, "GetSecurityDescriptorGroup");
    const int sacl = win_equal(name, "GetSecurityDescriptorSacl");
    if (!owner && !group && !sacl && !win_equal(name, "GetSecurityDescriptorDacl")) return 0;
    *result = 0u;
    if (header[0] != 1u) {
        process->last_error = 1305u;
        return 1;
    }
    if (!win_security_part(process, arg[0], control, owner ? WIN_SD_OWNER : group ? WIN_SD_GROUP : sacl ? WIN_SD_SACL : WIN_SD_DACL, &address)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (owner || group) {
        if (!win_store(process, arg[1], width, address) || !win_store(process, arg[2], 4u, (control & (owner ? 1u : 2u)) != 0u)) return 1;
    } else {
        const int present = (control & (sacl ? 0x0010u : 0x0004u)) != 0u;
        if (!win_store(process, arg[1], 4u, (uint32_t)present)) return 1;
        /* Without the list its pointer stays as it was. */
        if (present && !win_store(process, arg[2], width, address)) return 1;
        if (!win_store(process, arg[3], 4u, present && (control & (sacl ? 0x0020u : 0x0008u)))) return 1;
    }
    *status = XXEMUL_STATUS_OK;
    *result = 1u;
    return 1;
}
