/* FH4 encodes counts and state differences in a little-endian integer
 * whose low bits record its length. Image-relative relocations use four
 * bytes. Read exactly the encoded length so the tables may end at a page. */
#define WIN_FH4_ENTRY_LIMIT 2048u
#define WIN_FH4_TYPE_READ_LIMIT 65536u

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

enum {
    WIN_FH4_CATCH = 1u,
    WIN_FH4_SEPARATED = 2u,
    WIN_FH4_BBT = 4u,
    WIN_FH4_UNWIND = 8u,
    WIN_FH4_TRIES = 16u,
    WIN_FH4_EHS = 32u,
    WIN_FH4_NOEXCEPT = 64u
};

typedef struct win_fh4_function {
    uint32_t flags, start, parent_offset;
    uint64_t ip_map, unwind_map, try_map;
} win_fh4_function;

static int win_fh4_function_info(xxemul_windows *process, const win_seh_frame *frame, win_fh4_function *function)
{
    uint32_t info, start, flags, bbt, unwind = 0u, tries = 0u, ip, parent = 0u;
    uint64_t cursor = frame->function_entry;
    const uint64_t base = frame->image_base;
    if (!cursor || !win_fh4_read(process, &cursor, 4u, &start)) return 0;
    cursor = frame->handler_data;
    if (!win_fh4_read(process, &cursor, 4u, &info) || !info) return 0;
    cursor = base + info;
    if (!win_fh4_read(process, &cursor, 1u, &flags) || (flags & 0x80u) ||
        ((flags & WIN_FH4_BBT) && !win_fh4_unsigned(process, &cursor, &bbt)) ||
        ((flags & WIN_FH4_UNWIND) && !win_fh4_read(process, &cursor, 4u, &unwind)) ||
        ((flags & WIN_FH4_TRIES) && !win_fh4_read(process, &cursor, 4u, &tries)) ||
        !win_fh4_read(process, &cursor, 4u, &ip) ||
        ((flags & WIN_FH4_CATCH) && !win_fh4_unsigned(process, &cursor, &parent))) return 0;
    if ((flags & WIN_FH4_SEPARATED) && ip) {
        uint32_t count;
        cursor = base + ip;
        ip = 0u;
        if (!win_fh4_unsigned(process, &cursor, &count) || count > WIN_FH4_ENTRY_LIMIT) return 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t segment, table;
            if (!win_fh4_read(process, &cursor, 4u, &segment) || !win_fh4_read(process, &cursor, 4u, &table)) return 0;
            if (segment == start) { ip = table; break; }
        }
    }
    *function = (win_fh4_function){
        .flags = flags, .start = start, .parent_offset = parent,
        .ip_map = ip ? base + ip : 0u, .unwind_map = unwind ? base + unwind : 0u, .try_map = tries ? base + tries : 0u
    };
    return 1;
}

typedef struct win_fh4_handler {
    uint32_t fields[4]; /* adjectives, type RVA, object displacement, handler RVA */
    uint64_t continuations[2];
    uint8_t has_object, continuation_count;
} win_fh4_handler;

static int win_fh4_handler_info(xxemul_windows *process, const win_fh4_function *function, uint64_t base, uint64_t *cursor,
                               win_fh4_handler *handler)
{
    uint32_t flags;
    memset(handler, 0, sizeof(*handler));
    if (!win_fh4_read(process, cursor, 1u, &flags) || (flags & 0xc0u) ||
        ((flags & 1u) && !win_fh4_unsigned(process, cursor, &handler->fields[0])) ||
        ((flags & 2u) && !win_fh4_read(process, cursor, 4u, &handler->fields[1])) ||
        ((flags & 4u) && !win_fh4_unsigned(process, cursor, &handler->fields[2])) ||
        !win_fh4_read(process, cursor, 4u, &handler->fields[3]) || !handler->fields[3]) return 0;
    handler->has_object = (uint8_t)((flags >> 2u) & 1u);
    handler->continuation_count = (uint8_t)((flags >> 4u) & 3u);
    if (handler->continuation_count > 2u) return 0;
    for (unsigned i = 0; i < handler->continuation_count; ++i) {
        uint32_t address;
        if (flags & 8u) {
            if (!win_fh4_read(process, cursor, 4u, &address)) return 0;
            handler->continuations[i] = base + address;
        } else {
            if (!win_fh4_unsigned(process, cursor, &address)) return 0;
            handler->continuations[i] = base + function->start + address;
        }
    }
    return 1;
}

static int win_seh_cxx64_is_cxx(const win_seh_frame *frame);
static int win_seh_cxx64_match(xxemul_windows *process, const win_seh_frame *frame, const uint32_t *handler, uint32_t *catchable,
                               int *typed, uint32_t *budget);
static int win_seh_cxx64_build_object(xxemul_windows *process, win_seh_frame *frame, uint32_t adjectives, int32_t displacement,
                                      const uint32_t *catchable, xxemul_status *status);
static int win_seh_cxx64_drop_left(xxemul_windows *process, win_seh_frame *frame, xxemul_status *status);
static xxemul_status win_seh_cxx64_local(xxemul_windows *process, win_seh_frame *frame);
static xxemul_status win_seh_cxx64_unwind(xxemul_windows *process, win_seh_frame *frame);

static xxemul_status win_fh4_dispatch(xxemul_windows *process, win_seh_frame *frame)
{
    win_fh4_function function;
    win_seh_cxx_state *state = &frame->cxx;
    const uint64_t base = frame->image_base;
    uint32_t count;
    const int unwinding = frame->kind == WIN_SEH_UNWIND;
    if (!win_fh4_function_info(process, frame, &function)) return XXEMUL_STATUS_INVALID_IMAGE;
    memset(state, 0, sizeof(*state));
    state->wide = state->active = state->compressed = 1u;
    state->image_base = base;
    state->frame_pointer = frame->establisher_frame;
    state->is_cxx = (uint8_t)win_seh_cxx64_is_cxx(frame);
    if (state->is_cxx) {
        state->object = frame->information[1];
        state->throw_info = frame->information[2];
        state->throw_base = frame->information[3];
    } else if ((function.flags & WIN_FH4_EHS) && frame->code != 0x80000026u && frame->code != 0x80000029u) {
        return win_seh_cxx_disposition(process, frame, 1u);
    }
    if ((function.flags & WIN_FH4_CATCH) &&
        !win_load(process, frame->establisher_frame + function.parent_offset, 8u, &state->frame_pointer))
        return XXEMUL_STATUS_ADDRESS_FAULT;

    state->unwind_map = function.unwind_map;
    if (state->unwind_map) {
        if (!win_fh4_unsigned(process, &state->unwind_map, &count) || count > WIN_FH4_ENTRY_LIMIT) return XXEMUL_STATUS_INVALID_IMAGE;
        state->max_state = (int32_t)count;
    }
    if (frame->cxx_level_state) state->level = frame->cxx_level;
    else if (!win_fh4_ip_state(process, function.ip_map, function.start, (uint32_t)(frame->control_pc - base), &state->level))
        return XXEMUL_STATUS_INVALID_IMAGE;

    if (unwinding) {
        xxemul_status status;
        state->target_state = -1;
        if (frame->at_target && frame->cxx_target.transferring) state->target_state = frame->cxx_target.target_state;
        else if (frame->at_target && frame->code == 0x80000026u &&
                 !win_fh4_ip_state(process, function.ip_map, function.start, (uint32_t)(frame->target_ip - base), &state->target_state))
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (win_seh_cxx64_drop_left(process, frame, &status)) return status;
        return win_seh_cxx64_local(process, frame);
    }

    uint64_t tries = function.try_map;
    /* A handler can compare a long name against every catchable type. Bound
     * that work across the whole dispatch, as well as bounding the table. */
    uint32_t blocks = 0u, budget = WIN_FH4_ENTRY_LIMIT, type_budget = WIN_FH4_TYPE_READ_LIMIT;
    if (tries && (!win_fh4_unsigned(process, &tries, &blocks) || blocks > WIN_FH4_ENTRY_LIMIT)) return XXEMUL_STATUS_INVALID_IMAGE;
    for (uint32_t i = 0; i < blocks; ++i) {
        uint32_t low, high, catch_high, rva;
        if (!win_fh4_unsigned(process, &tries, &low) || !win_fh4_unsigned(process, &tries, &high) ||
            !win_fh4_unsigned(process, &tries, &catch_high) || !win_fh4_read(process, &tries, 4u, &rva) ||
            low > high || high > catch_high || catch_high > WIN_FH4_ENTRY_LIMIT) return XXEMUL_STATUS_INVALID_IMAGE;
        if (state->level < (int32_t)low || state->level > (int32_t)high) continue;
        uint64_t cursor = base + rva;
        if (!rva || !win_fh4_unsigned(process, &cursor, &count) || count > budget) return XXEMUL_STATUS_INVALID_IMAGE;
        if (count) {
            xxemul_status status;
            if (win_seh_cxx_translate(process, frame, &status)) return status;
        }
        budget -= count;
        for (uint32_t j = 0; j < count; ++j) {
            win_fh4_handler handler;
            uint32_t catchable[7] = {0};
            int typed;
            if (!win_fh4_handler_info(process, &function, base, &cursor, &handler)) return XXEMUL_STATUS_INVALID_IMAGE;
            if (!win_seh_cxx64_match(process, frame, handler.fields, catchable, &typed, &type_budget)) {
                if (!type_budget) return XXEMUL_STATUS_INVALID_IMAGE;
                continue;
            }
            state->target_state = (int32_t)low;
            state->try_high = (int32_t)catch_high;
            state->catch_handler = base + handler.fields[3];
            state->continuation_count = handler.continuation_count;
            memcpy(state->continuations, handler.continuations, sizeof(state->continuations));
            if (typed && handler.has_object) {
                xxemul_status status;
                if (win_seh_cxx64_build_object(process, frame, handler.fields[0], (int32_t)handler.fields[2], catchable, &status) ||
                    status != XXEMUL_STATUS_OK) return status;
            }
            return win_seh_cxx64_unwind(process, frame);
        }
    }
    if (state->is_cxx && (function.flags & (WIN_FH4_CATCH | WIN_FH4_NOEXCEPT)) == WIN_FH4_NOEXCEPT)
        return win_seh_cxx_terminate(process, frame);
    return win_seh_cxx_disposition(process, frame, 1u);
}
