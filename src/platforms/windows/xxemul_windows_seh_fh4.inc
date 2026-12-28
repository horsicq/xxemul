/* FH4 encodes counts and state differences in a little-endian integer
 * whose low bits record its length. Image-relative relocations use four
 * bytes. Read exactly the encoded length so the tables may end at a page. */
#define WIN_FH4_ENTRY_LIMIT 2048u

static int win_fh4_read(xxemul_windows *process, uint64_t *cursor, uint8_t bytes, uint32_t *value)
{
    uint8_t raw[4] = {0};
    if (bytes > sizeof(raw) || *cursor > UINT64_MAX - bytes || !win_read(process, *cursor, raw, bytes)) return 0;
    *value = win_le32(raw);
    *cursor += bytes;
    return 1;
}

static int win_fh4_unsigned(xxemul_windows *process, uint64_t *cursor, uint32_t *value)
{
    uint64_t temporary = *cursor;
    uint32_t first;
    if (!win_fh4_read(process, &temporary, 1u, &first)) return 0;
    uint8_t length = 1u;
    while (length < 5u && (first & (1u << (length - 1u)))) ++length;
    if (length == 5u) {
        *cursor = temporary;
        return win_fh4_read(process, cursor, 4u, value);
    }
    if (!win_fh4_read(process, cursor, length, value)) return 0;
    *value >>= length;
    return 1;
}

static int win_fh4_ip_state(xxemul_windows *process, uint64_t map, uint32_t start, uint32_t pc, int32_t *state)
{
    uint32_t count;
    *state = -1;
    if (!map) return 1;
    if (!win_fh4_unsigned(process, &map, &count) || count > WIN_FH4_ENTRY_LIMIT) return 0;
    for (uint32_t i = 0u; i < count; ++i) {
        uint32_t delta, level;
        if (!win_fh4_unsigned(process, &map, &delta) || delta > UINT32_MAX - start ||
            !win_fh4_unsigned(process, &map, &level) || level > WIN_FH4_ENTRY_LIMIT) return 0;
        start += delta;
        if (start > pc) break;
        *state = (int32_t)level - 1;
    }
    return 1;
}

typedef struct win_fh4_action {
    uint32_t target, object, kind, distance;
} win_fh4_action;

static int win_fh4_unwind_item(xxemul_windows *process, uint64_t *cursor, win_fh4_action *action)
{
    uint32_t encoded;
    if (!win_fh4_unsigned(process, cursor, &encoded)) return 0;
    *action = (win_fh4_action){.kind = encoded & 3u, .distance = encoded >> 2u};
    if (!action->distance) return 0;
    if (action->kind && !win_fh4_read(process, cursor, 4u, &action->target)) return 0;
    return !action->kind || action->kind == 3u || win_fh4_unsigned(process, cursor, &action->object);
}

static int win_fh4_unwind_entry(xxemul_windows *process, const win_seh_cxx_state *state, int32_t level,
                               int32_t *next_level, win_fh4_action *action)
{
    uint64_t cursor = state->unwind_map, at, next;
    if (level < 0 || level >= state->max_state || !cursor) return 0;
    for (int32_t i = 0; i < level; ++i)
        if (!win_fh4_unwind_item(process, &cursor, action)) return 0;
    at = cursor;
    if (!win_fh4_unwind_item(process, &cursor, action) || at < action->distance) return 0;
    next = at - action->distance;
    if (next < state->unwind_map) {
        *next_level = -1;
        return 1;
    }
    cursor = state->unwind_map;
    for (int32_t i = 0; i < level && cursor <= next; ++i) {
        win_fh4_action ignored;
        if (cursor == next) {
            *next_level = i;
            return 1;
        }
        if (!win_fh4_unwind_item(process, &cursor, &ignored)) return 0;
    }
    return 0;
}
