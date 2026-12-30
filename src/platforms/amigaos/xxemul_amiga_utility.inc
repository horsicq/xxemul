/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Bound complete traversals, including chains made with TAG_MORE. */
typedef struct utility_tags {
    uint32_t cursor, steps, tag, data;
} utility_tags;

static uint32_t utility_next(xxemul_amigaos *p, utility_tags *it)
{
    while (it->cursor && !p->terminal && it->steps++ < TEXT_LIMIT / 8) {
        uint32_t item = it->cursor;
        it->tag = get_number(p, item, 4);
        if (!it->tag) break;
        it->data = get_number(p, item + 4, 4);
        it->cursor += 8;
        switch (it->tag) {
            case 1: break; /* TAG_IGNORE */
            case 2: it->cursor = it->data; break;
            case 3: it->cursor += it->data * 8; break; /* TAG_SKIP */
            default: return item;
        }
    }
    it->cursor = 0;
    return 0;
}

static uint32_t utility_find_tag(xxemul_amigaos *p, uint32_t list, uint32_t tag)
{
    utility_tags it = {list, 0, 0, 0};
    uint32_t item;
    while ((item = utility_next(p, &it)) != 0)
        if (it.tag == tag) return item;
    return 0;
}

static uint32_t utility_tag_data(xxemul_amigaos *p, uint32_t list, uint32_t tag, uint32_t fallback)
{
    uint32_t item = utility_find_tag(p, list, tag);
    return item ? get_number(p, item + 4, 4) : fallback;
}

static int utility_contains(xxemul_amigaos *p, uint32_t array, uint32_t tag)
{
    for (unsigned i = 0; array && i < TEXT_LIMIT / 4 && !p->terminal; ++i) {
        uint32_t entry = get_number(p, array + i * 4, 4);
        if (!entry) break;
        if (entry == tag) return 1;
    }
    return 0;
}

static void utility_refresh(xxemul_amigaos *p, uint32_t dest, uint32_t list)
{
    utility_tags it = {list, 0, 0, 0};
    if (!dest) return;
    while (utility_next(p, &it)) {
        store_number(p, dest, it.tag);
        store_number(p, dest + 4, it.data);
        dest += 8;
    }
    store_number(p, dest, 0);
}

static uint32_t utility_clone(xxemul_amigaos *p, uint32_t list)
{
    utility_tags it = {list, 0, 0, 0};
    uint32_t count = 1, dest;
    while (utility_next(p, &it)) ++count;
    dest = allocate(p, count * 8, 0x10001u);
    utility_refresh(p, dest, list);
    return dest;
}

static uint32_t utility_change_tags(xxemul_amigaos *p, unsigned lvo, uint32_t dest, uint32_t source, uint32_t flags)
{
    utility_tags it = {dest, 0, 0, 0};
    uint32_t item, count = 0;
    while ((item = utility_next(p, &it)) != 0) {
        uint32_t other, data;
        if (lvo == 96) {
            if (utility_contains(p, source, it.tag) == !!flags) store_number(p, item, 1);
            else ++count;
            continue;
        }
        other = utility_find_tag(p, source, it.tag);
        if (!other) {
            if (lvo == 60 && !flags) store_number(p, item, 1);
            continue;
        }
        data = get_number(p, other + 4, 4);
        switch (lvo) {
            case 42: flags = it.data ? flags | data : flags & ~data; break;
            case 54:
                if (it.data == data) store_number(p, item, 1);
                else if (flags) store_number(p, other + 4, it.data);
                break;
            case 60: store_number(p, item, data ? data : 1); break;
            case 186: store_number(p, item + 4, data); break;
        }
    }
    return lvo == 96 ? count : flags;
}

/* utility/pack.h describes a base tag followed by packed structure offsets.
 * Bits 27..28 select a byte, word, longword, or individual bit. */
static uint32_t utility_pack(xxemul_amigaos *p, uint32_t data, uint32_t table, uint32_t list, int unpack)
{
    uint32_t base, count = 0;
    if (!table || !data || !list) return 0;
    base = get_number(p, table, 4);
    for (unsigned i = 0; i < TEXT_LIMIT / 4 && !p->terminal; ++i) {
        uint32_t op = get_number(p, table += 4, 4), item, arg, address, value;
        unsigned type, size, invert;
        if (!op) break;
        if (op == UINT32_MAX) {
            base = get_number(p, table += 4, 4);
            continue;
        }
        if (op & (unpack ? 0x40000000u : 0x20000000u)) continue;
        item = utility_find_tag(p, list, base + ((op >> 16) & 1023));
        if (!item) continue;
        arg = get_number(p, item + 4, 4);
        address = data + (op & 8191);
        type = (op >> 27) & 3;
        size = type == 3 ? 1 : 1u << type;
        invert = op >> 31;
        if (type == 3) {
            uint32_t mask = 1u << ((op >> 13) & 7);
            value = get_number(p, address, 1);
            if (unpack) store_number(p, arg, (!!(value & mask) != invert) ? UINT32_MAX : 0);
            else {
                if ((!!arg || (op & 0x4000000u)) != invert) value |= mask;
                else value &= ~mask;
                store_byte(p, address, (uint8_t)value);
            }
        } else if (unpack) {
            value = get_number(p, address, size);
            if (invert && size == 1) value = (uint32_t)(int8_t)value;
            if (invert && size == 2) value = (uint32_t)(int16_t)value;
            store_number(p, arg, value);
        } else if (size == 1) store_byte(p, address, (uint8_t)arg);
        else if (size == 2) store_word(p, address, (uint16_t)arg);
        else store_number(p, address, arg);
        ++count;
    }
    return count;
}

static uint32_t utility_case(uint32_t c, int upper)
{
    c &= 255;
    if (upper) {
        if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7)) c -= 32;
    } else if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7)) c += 32;
    return c;
}

static uint32_t utility_compare(xxemul_amigaos *p, uint32_t a, uint32_t b, uint32_t n, int exact)
{
    while (n-- && !p->terminal) {
        uint32_t x = get_number(p, a++, 1), y = get_number(p, b++, 1);
        if (!exact) {
            x = utility_case(x, 1);
            y = utility_case(y, 1);
        }
        if (x != y || !x) return x - y;
    }
    return 0;
}

/* Gregorian dates measured from Sunday 1 January 1978, independent of host
 * time zone and the range of time_t. */
static unsigned utility_leap(unsigned year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static unsigned utility_month(unsigned year, unsigned month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[month - 1] + (month == 2 && utility_leap(year));
}

static void utility_amiga_date(xxemul_amigaos *p, uint32_t seconds, uint32_t addr)
{
    unsigned year = 1978, month = 1, days = seconds / 86400;
    store_word(p, addr, (uint16_t)(seconds % 60));
    store_word(p, addr + 2, (uint16_t)(seconds / 60 % 60));
    store_word(p, addr + 4, (uint16_t)(seconds / 3600 % 24));
    store_word(p, addr + 12, (uint16_t)(days % 7));
    while (days >= 365 + utility_leap(year)) {
        days -= 365 + utility_leap(year);
        ++year;
    }
    while (days >= utility_month(year, month)) {
        days -= utility_month(year, month);
        ++month;
    }
    store_word(p, addr + 6, (uint16_t)(days + 1));
    store_word(p, addr + 8, (uint16_t)month);
    store_word(p, addr + 10, (uint16_t)year);
}

static uint32_t utility_seconds(xxemul_amigaos *p, uint32_t addr, int check)
{
    uint32_t second = get_number(p, addr, 2), minute = get_number(p, addr + 2, 2), hour = get_number(p, addr + 4, 2);
    uint32_t day = get_number(p, addr + 6, 2), month = get_number(p, addr + 8, 2), year = get_number(p, addr + 10, 2);
    uint64_t days = 0, seconds;
    if (year < 1978 || year > 2114 || month < 1 || month > 12 || !day) return 0;
    if (check && (second > 59 || minute > 59 || hour > 23 || day > utility_month(year, month))) return 0;
    for (unsigned i = 1978; i < year; ++i) days += 365 + utility_leap(i);
    for (unsigned i = 1; i < month; ++i) days += utility_month(year, i);
    seconds = (days + day - 1) * 86400 + hour * 3600 + minute * 60 + second;
    return seconds <= UINT32_MAX ? (uint32_t)seconds : 0;
}

/* Only no_Object at offset 0 is public. The following private guest fields
 * hold use count, parent, pending message, namespace flags, list and node.
 * Keeping the node in guest RAM lets the regular Exec list primitives
 * handle insertion, ordering and removal. */
#define NAMED_LIST 20u
#define NAMED_NODE 32u
#define NAMED_NAME 48u

static uint32_t utility_alloc_object(xxemul_amigaos *p, uint32_t name, uint32_t tags)
{
    char text[1024];
    uint32_t space, offset, object;
    if (!name || !guest_string(p, name, text, sizeof(text))) return 0;
    space = utility_tag_data(p, tags, 4001, 0);
    offset = (NAMED_NAME + (uint32_t)strlen(text) + 4) & ~3u;
    if (space > UINT32_MAX - offset) return 0;
    object = allocate(p, offset + space, 0x10001u);
    if (!object) return 0;
    if (space) store_number(p, object, object + offset);
    store_number(p, object + 4, 1);
    if (utility_tag_data(p, tags, 4000, 0)) {
        store_number(p, object + 16, 4 | (utility_tag_data(p, tags, 4003, 0) & 3));
        exec_list_init(p, object + NAMED_LIST);
    }
    store_byte(p, object + NAMED_NODE + 9, (uint8_t)utility_tag_data(p, tags, 4002, 0));
    store_number(p, object + NAMED_NODE + 10, object + NAMED_NAME);
    write_guest(p, object + NAMED_NAME, text, strlen(text) + 1);
    return object;
}

static uint32_t utility_object(xxemul_amigaos *p, uint32_t parent, uint32_t name, uint32_t last, uint32_t add)
{
    uint32_t list = parent ? parent + NAMED_LIST : UTILITY_ROOT;
    uint32_t flags = parent ? get_number(p, parent + 16, 4) : 4;
    uint32_t previous = last ? last + NAMED_NODE : list, node;
    int8_t priority = 0;
    if (!(flags & 4)) return 0;
    if (add) {
        if (get_number(p, add + 8, 4) || get_number(p, add + 12, 4)) return 0;
        priority = (int8_t)get_number(p, add + NAMED_NODE + 9, 1);
        name = add + NAMED_NAME;
    }
    node = get_number(p, previous, 4);
    for (unsigned i = 0; node && node != list + 4 && !p->terminal && i < TEXT_LIMIT / NAMED_NAME; ++i) {
        uint32_t other = node - NAMED_NODE;
        if (!name || !utility_compare(p, name, other + NAMED_NAME, UINT32_MAX, flags & 2)) {
            if (!add) {
                store_number(p, other + 4, get_number(p, other + 4, 4) + 1);
                return other;
            }
            if (flags & 1) return 0;
        }
        if (add && (int8_t)get_number(p, node + 9, 1) >= priority) previous = node;
        node = get_number(p, node, 4);
    }
    if (!add || node != list + 4) return 0;
    exec_insert(p, list, add + NAMED_NODE, previous);
    store_number(p, add + 8, list);
    return 1;
}

static void utility_release_object(xxemul_amigaos *p, uint32_t object)
{
    uint32_t uses = get_number(p, object + 4, 4), msg = get_number(p, object + 12, 4);
    if (uses) store_number(p, object + 4, --uses);
    if (!uses && msg) {
        store_number(p, object + 12, 0);
        store_number(p, msg + 10, object);
        exec_reply_msg(p, msg);
    }
}

static uint32_t utility_remove_object(xxemul_amigaos *p, uint32_t object, uint32_t msg)
{
    if (!object || !get_number(p, object + 8, 4)) {
        if (msg) {
            store_number(p, msg + 10, 0);
            exec_reply_msg(p, msg);
            if (object) utility_release_object(p, object);
        }
        return 0;
    }
    if (!msg && get_number(p, object + 4, 4) > 1) return 0;
    exec_remove(p, object + NAMED_NODE);
    store_number(p, object + 8, 0);
    store_number(p, object + 12, msg);
    utility_release_object(p, object);
    return 1;
}

static void utility_call(xxemul_amigaos *p, unsigned lvo)
{
    xxemul_m68k_state *r = &p->e->m68k;
    uint32_t x = r->d[0], y = r->d[1], a = r->a[0], b = r->a[1], c = r->a[2];
    switch (lvo) {
        case 30: r->d[0] = utility_find_tag(p, a, x); break;
        case 36: r->d[0] = utility_tag_data(p, a, x, y); break;
        case 42: case 96: r->d[0] = utility_change_tags(p, lvo, a, b, x); break;
        case 48: {
            utility_tags it = {a ? get_number(p, a, 4) : 0, 0, 0, 0};
            r->d[0] = utility_next(p, &it);
            if (a) store_number(p, a, it.cursor);
            break;
        }
        case 54: case 60: case 186: utility_change_tags(p, lvo, a, b, x); break;
        case 66: r->d[0] = x <= UINT32_MAX / 8 ? allocate(p, x * 8, 0x10001u) : 0; break;
        case 72: r->d[0] = utility_clone(p, a); break;
        case 78: release(p, a); break;
        case 84: utility_refresh(p, a, b); break;
        case 90: r->d[0] = (uint32_t)utility_contains(p, a, x); break;
        case 102: /* Hook.h_Entry receives A0, A2 and A1. Its RTS returns to the original caller. */
            r->pc = get_number(p, a + 8, 4);
            break;
        case 120: utility_amiga_date(p, x, a); break;
        case 126: case 132: r->d[0] = utility_seconds(p, a, lvo == 132); break;
        case 138: case 144: r->d[0] = x * y; break;
        case 150: case 156:
            if (!y) r->sr |= 2u;
            else if (lvo == 150) {
                r->d[0] = (uint32_t)((int64_t)(int32_t)x / (int32_t)y);
                r->d[1] = (uint32_t)((int64_t)(int32_t)x % (int32_t)y);
            } else {
                r->d[0] = x / y;
                r->d[1] = x % y;
            }
            break;
        case 162: case 168: r->d[0] = utility_compare(p, a, b, lvo == 162 ? UINT32_MAX : x, 0); break;
        case 174: case 180: r->d[0] = utility_case(x, lvo == 174); break;
        case 198: case 204: {
            uint64_t product = lvo == 198 ? (uint64_t)((int64_t)(int32_t)x * (int32_t)y) : (uint64_t)x * y;
            r->d[0] = (uint32_t)(product >> 32);
            r->d[1] = (uint32_t)product;
            break;
        }
        case 210: case 216: r->d[0] = utility_pack(p, a, b, c, lvo == 216); break;
        case 222: r->d[0] = b ? utility_object(p, a, 0, 0, b) : 0; break;
        case 228: r->d[0] = utility_alloc_object(p, a, b); break;
        case 234: r->d[0] = utility_remove_object(p, a, 0); break;
        case 240: r->d[0] = utility_object(p, a, b, c, 0); break;
        case 246: if (a && !get_number(p, a + 8, 4) && !get_number(p, a + 12, 4)) release(p, a); break;
        case 252: r->d[0] = a ? a + NAMED_NAME : 0; break;
        case 258: if (a) utility_release_object(p, a); break;
        case 264: utility_remove_object(p, a, b); break;
        case 270: r->d[0] = ++p->unique_id; break;
        default: unknown(p, LIB_UTILITY, lvo); break;
    }
}
