/* SPDX-License-Identifier: MIT */
/* A mux contains up to 64 events or up to 64 mutexes of the same kind. */
static unsigned os2_take_mutex(xxemul_os2 *p, unsigned index)
{
    if (p->mutexes[index].requests == UINT16_MAX) return OS2_TOO_MANY_SEM_REQUESTS;
    ++p->mutexes[index].requests;
    p->mutexes[index].owner = p->threads[p->current_thread].tid;
    if (!p->mutexes[index].abandoned) return OS2_OK;
    p->mutexes[index].abandoned = 0u;
    return 105u; /* ERROR_SEM_OWNER_DIED */
}

static int os2_mux_member(const xxemul_os2 *p, uint32_t handle)
{
    for (unsigned i = 0; i < OS2_MUX_LIMIT; ++i) {
        const os2_mux *mux = &p->mux[i];
        for (unsigned j = 0; j < mux->count; ++j)
            if (mux->items[j].handle == handle) return 1;
    }
    return 0;
}

static int os2_is_event(uint32_t handle)
{
    return handle - OS2_EVENT_HANDLE_BASE - 1u < OS2_MUTEX_COUNT;
}

static unsigned os2_mux_add(const xxemul_os2 *p, os2_mux *mux, const uint8_t *record)
{
    uint32_t handle = os2_get32(record);
    int event = os2_is_event(handle);
    if (mux->count == 64u) return OS2_TOO_MANY_HANDLES;
    if (event) {
        if (!p->events[handle - OS2_EVENT_HANDLE_BASE - 1u].used) return OS2_INVALID_HANDLE;
    } else {
        unsigned index = handle - OS2_MUTEX_HANDLE_BASE - 1u;
        if (index >= OS2_MUTEX_COUNT || !p->mutexes[index].used) return OS2_INVALID_HANDLE;
    }
    if (mux->count && os2_is_event(mux->items[0].handle) != event) return 292u;
    for (unsigned i = 0u; i < mux->count; ++i)
        if (mux->items[i].handle == handle) return 284u;
    mux->items[mux->count].handle = handle;
    mux->items[mux->count++].user = os2_get32(record + 4u);
    return OS2_OK;
}

static int os2_mux_ready(const xxemul_os2 *p, const os2_mux *mux, uint32_t tid)
{
    for (unsigned i = 0; i < mux->count; ++i) {
        uint32_t h = mux->items[i].handle;
        int ready;
        if (os2_is_event(h)) ready = p->events[h - OS2_EVENT_HANDLE_BASE - 1u].posts != 0u;
        else {
            unsigned index = h - OS2_MUTEX_HANDLE_BASE - 1u;
            ready = !p->mutexes[index].requests || p->mutexes[index].owner == tid;
        }
        if (mux->flags & 2u) {
            if (ready) return (int)i;
        } else if (!ready) return -1;
    }
    return mux->flags & 2u ? -1 : (int)mux->count - 1;
}

static unsigned os2_mux_wait(xxemul_os2 *p, os2_mux *mux, const uint32_t *a)
{
    uint8_t *out = os2_memory(p, a[2], 4u);
    if (!out) return OS2_INVALID_ADDRESS;
    if (!mux->count) return 286u;
    os2_serial_poll(p);
    int ready = os2_mux_ready(p, mux, p->threads[p->current_thread].tid);
    if (ready < 0) return os2_block_thread(p, 340u, a[0], a[1]);
    unsigned rc = OS2_OK;
    if (!os2_is_event(mux->items[0].handle)) {
        /* Validate every request before taking any mutex for WAIT_ALL. */
        unsigned start = mux->flags & 2u ? (unsigned)ready : 0u;
        for (unsigned i = start; i <= (unsigned)ready; ++i)
            if (p->mutexes[mux->items[i].handle - OS2_MUTEX_HANDLE_BASE - 1u].requests == UINT16_MAX) return OS2_TOO_MANY_SEM_REQUESTS;
        for (unsigned i = start; i <= (unsigned)ready; ++i) {
            unsigned acquired = os2_take_mutex(p, mux->items[i].handle - OS2_MUTEX_HANDLE_BASE - 1u);
            if (acquired) rc = acquired;
        }
    }
    os2_put32(out, mux->items[ready].user);
    return rc;
}

static unsigned os2_mux_call(xxemul_os2 *p, unsigned ordinal, const uint32_t *a)
{
    if (ordinal == 337u || ordinal == 338u) {
        uint8_t *out = os2_memory(p, a[1], 4u);
        const char *name = a[0] ? os2_string(p, a[0], 256u) : NULL;
        unsigned vacant = OS2_MUX_LIMIT;
        if (!out || (a[0] && !name)) return OS2_INVALID_ADDRESS;
        if (name && (strlen(name) < 8u || !os2_equal_n(name, "\\SEM32\\", 7u))) return 123u;
        for (unsigned i = 0u; i < OS2_MUX_LIMIT; ++i) {
            os2_mux *mux = &p->mux[i];
            if (!mux->references) {
                if (vacant == OS2_MUX_LIMIT) vacant = i;
            } else if (name ? os2_equal(mux->name, name) : ordinal == 338u && os2_get32(out) == OS2_MUX_BASE + i) {
                if (ordinal == 337u) return 285u;
                if (mux->references == UINT32_MAX) return 291u;
                ++mux->references;
                os2_put32(out, OS2_MUX_BASE + i);
                return OS2_OK;
            }
        }
        if (ordinal == 338u) return name ? 187u : OS2_INVALID_HANDLE;
        if ((a[4] & ~1u) != 2u && (a[4] & ~1u) != 4u) return OS2_INVALID_PARAMETER;
        if (vacant == OS2_MUX_LIMIT || a[2] > 64u) return OS2_TOO_MANY_HANDLES;
        const uint8_t *records = os2_memory(p, a[3], 8u * a[2]);
        if (a[2] && !records) return OS2_INVALID_ADDRESS;
        os2_mux mux = {.flags = a[4], .references = 1u};
        if (name) memcpy(mux.name, name, strlen(name) + 1u);
        for (unsigned i = 0u; i < a[2]; ++i) {
            unsigned rc = os2_mux_add(p, &mux, records + i * 8u);
            if (rc) return rc;
        }
        p->mux[vacant] = mux;
        os2_put32(out, OS2_MUX_BASE + vacant);
        return OS2_OK;
    }
    unsigned index = a[0] - OS2_MUX_BASE;
    if (index >= OS2_MUX_LIMIT || !p->mux[index].references) return OS2_INVALID_HANDLE;
    os2_mux *mux = p->mux + index;
    switch (ordinal) {
        case 339:
            if (!--mux->references) memset(mux, 0, sizeof(*mux));
            return OS2_OK;
        case 340: return os2_mux_wait(p, mux, a);
        case 341: {
            const uint8_t *record = os2_memory(p, a[1], 8u);
            return record ? os2_mux_add(p, mux, record) : OS2_INVALID_ADDRESS;
        }
        case 342:
            for (unsigned i = 0u; i < mux->count; ++i) {
                if (mux->items[i].handle != a[1]) continue;
                memmove(mux->items + i, mux->items + i + 1u, (--mux->count - i) * sizeof(*mux->items));
                return OS2_OK;
            }
            return 187u;
        case 343: {
            uint8_t *count = os2_memory(p, a[1], 4u), *flags = os2_memory(p, a[3], 4u);
            if (!count || !flags) return OS2_INVALID_ADDRESS;
            uint32_t capacity = os2_get32(count);
            os2_put32(count, mux->count);
            if (capacity < mux->count) return 289u;
            uint8_t *records = os2_memory(p, a[2], 8u * mux->count);
            if (mux->count && !records) return OS2_INVALID_ADDRESS;
            os2_put32(flags, mux->flags);
            for (unsigned i = 0u; i < mux->count; ++i) {
                os2_put32(records + 8u * i, mux->items[i].handle);
                os2_put32(records + 8u * i + 4u, mux->items[i].user);
            }
            return OS2_OK;
        }
        default: return OS2_INVALID_FUNCTION;
    }
}
