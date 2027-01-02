/* Each lock belongs to a guest file object. All duplicated handles resolve
 * to its root slot and closing the last one removes its ranges. */
static int win_range_intersects(const win_file_range *lock, uint64_t start, uint64_t length)
{
    if (!lock->length || !length) return 0;
    return start >= lock->start ? start - lock->start < lock->length : lock->start - start < length;
}

static void win_range_close(xxemul_windows *p, const win_handle *file)
{
    if (!p->file_range_count) return;
    size_t owner = (size_t)(file - p->handles) + 1u;
    for (size_t i = 0u; i < WIN_FILE_RANGES; ++i)
        if (p->file_ranges[i].owner == owner) {
            p->file_ranges[i].owner = 0u;
            --p->file_range_count;
        }
}

/* CopyFile reads through a handle of its own, which every exclusive lock stops. */
static int win_range_stops_copy(xxemul_windows *p, const char *host)
{
    for (size_t i = 0u; p->file_range_count && i < WIN_FILE_RANGES; ++i) {
        const win_file_range *lock = &p->file_ranges[i];
        if (!lock->owner || lock->owner > WIN_MAX_HANDLES || !lock->exclusive) continue;
        const win_handle *file = &p->handles[lock->owner - 1u];
        const int64_t size = file->io ? xx_io_size(file->io) : 0;
        if (size > 0 && win_range_intersects(lock, 0u, (uint64_t)size) && win_scratch_same_path(host, file->file_path)) return 1;
    }
    return 0;
}

static int win_range_allowed(xxemul_windows *p, const win_handle *file, int writing, uint64_t length)
{
    if (!p->file_range_count || !file || file->kind != WIN_HANDLE_FILE || !file->file_path[0] || !file->io || !length) return 1;
    int64_t position = -1;
    for (size_t i = 0u; i < WIN_FILE_RANGES; ++i) {
        const win_file_range *lock = &p->file_ranges[i];
        if (!lock->owner || lock->owner > WIN_MAX_HANDLES || (!writing && !lock->exclusive)) continue;
        const win_handle *other = p->handles + lock->owner - 1u;
        if ((other == file && lock->exclusive) || !win_scratch_same_path(file->file_path, other->file_path)) continue;
        if (position < 0) position = win_file_append_only(file) && writing ? xx_io_total_size(file->io) : xx_io_tell(file->io);
        if (position >= 0 && win_range_intersects(lock, (uint64_t)position, length)) {
            p->last_error = 33u; /* ERROR_LOCK_VIOLATION */
            return 0;
        }
    }
    return 1;
}

static uint32_t win_range_call(xxemul_windows *p, const char *name, const uint64_t *a)
{
    const int unlock = win_prefix(name, "Unlock"), extended = win_suffix(name, "Ex");
    const uint8_t width = win_word_size(p->emulator);
    win_handle *file = win_handle_at(p, a[0]), *event = NULL;
    if (!file || file->kind != WIN_HANDLE_FILE || !file->io || !file->file_path[0]) return 6u;
    if (!(file->file_access & 0xc0000001u)) return 5u;
    uint64_t overlap = extended ? a[unlock ? 4u : 5u] : 0u;
    uint64_t start, length;
    unsigned lo = extended && unlock ? 2u : 3u;
    length = (uint32_t)a[lo] | (a[lo + 1u] << 32u);
    if (extended) {
        uint64_t handle;
        if (!overlap || (unlock ? (uint32_t)a[1] : (uint32_t)a[2] || ((uint32_t)a[1] & ~3u))) return 87u;
        if (!win_load(p, overlap + 2u * width, 8u, &start) ||
            !win_load(p, overlap + 2u * width + 8u, width, &handle)) return 998u;
        if (handle && !unlock) { /* an unlock does not use the event */
            /* Guest handles are consecutive. Only interpret bit zero as an
             * OVERLAPPED tag when the exact handle has no live object. */
            event = win_handle_at(p, handle);
            if (!event && (handle & 1u)) event = win_handle_at(p, handle & ~UINT64_C(1));
            if (event && event->kind != WIN_HANDLE_EVENT) event = NULL; /* Windows takes any value */
        }
    } else start = (uint32_t)a[1] | (a[2] << 32u);
    if (length && length - 1u > UINT64_MAX - start) return 87u;
    int exclusive = !extended || (a[1] & 2u);
    win_file_range *slot = NULL;
    uint16_t owner = (uint16_t)(file - p->handles + 1u);
    for (size_t i = 0u; i < WIN_FILE_RANGES; ++i) {
        win_file_range *lock = &p->file_ranges[i];
        if (!lock->owner) {
            if (!slot && !unlock) slot = lock;
        } else if (unlock) {
            if (owner == lock->owner && start == lock->start && length == lock->length) { slot = lock; break; }
        } else if (lock->owner <= WIN_MAX_HANDLES && (exclusive || lock->exclusive) &&
                   win_range_intersects(lock, start, length) &&
                   win_scratch_same_path(file->file_path, p->handles[lock->owner - 1u].file_path)) return 33u;
    }
    if (!slot) return unlock ? 158u : 167u;
    if (extended && (!win_store(p, overlap, width, 0u) || !win_store(p, overlap + width, width, 0u))) return 998u;
    if (unlock) {
        slot->owner = 0u;
        --p->file_range_count;
    } else {
        *slot = (win_file_range){start, length, owner, (uint8_t)exclusive};
        ++p->file_range_count;
    }
    if (event) event->signaled = 1u;
    return 0u;
}
