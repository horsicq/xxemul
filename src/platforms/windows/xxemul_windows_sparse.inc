/* Reservations outside the flat guest region. The region holds the image, the
 * heaps, small stacks and small VirtualAlloc allocations. Runtimes such as Go also
 * reserve hundreds of megabytes that they barely touch, and reserve at fixed
 * addresses. Those live here: a page only costs host memory once it is written.
 * A DLL without relocations is also mapped here when its own address lies
 * outside the region. Nothing in this file is reachable through region_data. */
#define WIN_SPARSE_CHUNK UINT64_C(0x10000)
#define WIN_SPARSE_CHUNK_PAGES 16u
#define WIN_SPARSE_COPIED 0x8000u /* As xxemul_windows_page.copied. */
#define WIN_SPARSE_LIMIT32 UINT64_C(0x7ffe0000) /* KUSER_SHARED_DATA and the kernel start here. */
#define WIN_SPARSE_LIMIT64 UINT64_C(0x7ffffffe0000)
#define WIN_SPARSE_FIRST32 UINT64_C(0x10000000)
#define WIN_SPARSE_FIRST64 UINT64_C(0x200000000)
#define WIN_SPARSE_MAX_RESERVED (UINT64_C(16) << 30) /* Bounds the page tables. */
#define WIN_SPARSE_MAX_HOST_CHUNKS 0x4000u           /* 1 GiB of touched memory. */
struct win_sparse {
    uint64_t base, size;
    uint32_t initial_protect;
    uint16_t *pages; /* PAGE_* protection of a committed page, 0 when only reserved; WIN_SPARSE_COPIED. */
    uint8_t **chunks;
    uint8_t *flat; /* Contiguous backing of a mapped DLL; the chunks point into it. */
    size_t first_page; /* Large stacks allocate metadata for their upper pages as needed. */
};
static int win_stack_guard(xxemul_windows *p, win_sparse *s, uint64_t allocation, uint64_t page);
static void win_stack_note_protection(xxemul_windows *p, uint64_t allocation, uint64_t end, uint32_t protect);
static uint32_t win_memory_page_protect(uint32_t type, uint32_t initial_protect, int copied, uint32_t protect);
static void win_stack_forget(xxemul_windows *p, uint64_t base);

static int win_sparse_ensure(win_sparse *s, size_t first)
{
    size_t total = (size_t)(s->size / 4096u), count = total - s->first_page, needed, shift;
    uint16_t *pages;
    uint8_t **chunks;
    if (first >= s->first_page) return 1;
    needed = total - (first & ~(size_t)(WIN_SPARSE_CHUNK_PAGES - 1u));
    if (needed < count * 2u) needed = count * 2u;
    if (needed > total) needed = total;
    pages = (uint16_t *)calloc(needed, sizeof(*pages));
    chunks = (uint8_t **)calloc(needed / WIN_SPARSE_CHUNK_PAGES, sizeof(*chunks));
    if (!pages || !chunks) {
        free(pages);
        free(chunks);
        return 0;
    }
    shift = needed - count;
    if (count) {
        memcpy(pages + shift, s->pages, count * sizeof(*pages));
        memcpy(chunks + shift / WIN_SPARSE_CHUNK_PAGES, s->chunks, count / WIN_SPARSE_CHUNK_PAGES * sizeof(*chunks));
    }
    free(s->pages);
    free(s->chunks);
    s->pages = pages;
    s->chunks = chunks;
    s->first_page = total - needed;
    return 1;
}

static uint16_t *win_sparse_page(win_sparse *s, size_t index)
{
    return index < s->first_page ? NULL : &s->pages[index - s->first_page];
}

static uint16_t win_sparse_protection(win_sparse *s, size_t index)
{
    uint16_t *page = win_sparse_page(s, index);
    return page ? (uint16_t)(*page & ~WIN_SPARSE_COPIED) : 0u;
}
static win_sparse *win_sparse_find(xxemul_windows *p, uint64_t address)
{
    size_t i;
    if (p->sparse_last < p->sparse_count && address - p->sparse[p->sparse_last].base < p->sparse[p->sparse_last].size) return &p->sparse[p->sparse_last];
    for (i = 0u; i < p->sparse_count; ++i) {
        if (address - p->sparse[i].base < p->sparse[i].size) {
            p->sparse_last = i;
            return &p->sparse[i];
        }
    }
    return NULL;
}
static void win_sparse_drop_chunk(xxemul_windows *p, win_sparse *s, size_t chunk)
{
    if (!s->chunks[chunk]) return;
    if (s->flat) {
        memset(s->chunks[chunk], 0, (size_t)WIN_SPARSE_CHUNK);
        return;
    }
    free(s->chunks[chunk]);
    s->chunks[chunk] = NULL;
    --p->sparse_host_chunks;
}
static void win_sparse_release(xxemul_windows *p, win_sparse *s)
{
    size_t i, count = ((size_t)(s->size / 4096u) - s->first_page) / WIN_SPARSE_CHUNK_PAGES, index = (size_t)(s - p->sparse);
    win_stack_forget(p, s->base);
    for (i = 0u; !s->flat && i < count; ++i) win_sparse_drop_chunk(p, s, i);
    free(s->flat);
    free(s->chunks);
    free(s->pages);
    p->sparse_reserved -= s->size;
    p->sparse[index] = p->sparse[--p->sparse_count];
    p->sparse_last = 0u;
}
static void win_sparse_destroy(xxemul_windows *p)
{
    while (p->sparse_count) win_sparse_release(p, &p->sparse[p->sparse_count - 1u]);
    free(p->sparse);
    p->sparse = NULL;
}
/* First byte after whatever occupies [base, base + size), or 0 when it is free. */
static uint64_t win_sparse_conflict(xxemul_windows *p, uint64_t base, uint64_t size)
{
    uint64_t region = p->emulator->region_address, region_end = region + p->emulator->region_size;
    size_t i;
    if (base < region_end && region < base + size) return region_end;
    for (i = 0u; i < p->sparse_count; ++i)
        if (base < p->sparse[i].base + p->sparse[i].size && p->sparse[i].base < base + size) return p->sparse[i].base + p->sparse[i].size;
    return 0u;
}
/* MEM_RESERVE, optionally with MEM_COMMIT. wanted == 0 lets the system choose. */
static uint64_t win_sparse_reserve_ex(xxemul_windows *p, uint64_t wanted, uint64_t bytes, uint32_t protect, int commit, int stack)
{
    int wide = win_word_size(p->emulator) == 8u;
    uint64_t limit = wide ? WIN_SPARSE_LIMIT64 : WIN_SPARSE_LIMIT32, base = wanted & ~(WIN_SPARSE_CHUNK - 1u), size, next;
    win_sparse *s;
    size_t i, page_count;
    if (wanted >= limit || bytes > WIN_SPARSE_MAX_RESERVED) {
        p->last_error = wanted >= limit ? 87u : 8u;
        return 0u;
    }
    size = (wanted - base + bytes + WIN_SPARSE_CHUNK - 1u) & ~(WIN_SPARSE_CHUNK - 1u);
    if (size > WIN_SPARSE_MAX_RESERVED - p->sparse_reserved) {
        p->last_error = 8u;
        return 0u;
    }
    if (wanted) {
        if (!base || size > limit - base || win_sparse_conflict(p, base, size)) {
            p->last_error = 487u;
            return 0u;
        }
    } else {
        base = wide ? WIN_SPARSE_FIRST64 : WIN_SPARSE_FIRST32;
        while (size <= limit - base && (next = win_sparse_conflict(p, base, size)) != 0u) {
            base = (next + WIN_SPARSE_CHUNK - 1u) & ~(WIN_SPARSE_CHUNK - 1u);
            if (base >= limit) break;
        }
        if (base >= limit || size > limit - base) {
            p->last_error = 8u;
            return 0u;
        }
    }
    if (p->sparse_count == p->sparse_capacity) {
        size_t capacity = p->sparse_capacity ? p->sparse_capacity * 2u : 8u;
        win_sparse *grown = (win_sparse *)realloc(p->sparse, capacity * sizeof(*grown));
        if (!grown) {
            p->last_error = 8u;
            return 0u;
        }
        p->sparse = grown;
        p->sparse_capacity = capacity;
    }
    s = &p->sparse[p->sparse_count];
    memset(s, 0, sizeof(*s));
    page_count = (size_t)(size / 4096u);
    s->base = base;
    s->size = size;
    s->initial_protect = protect;
    s->first_page = page_count;
    if (!stack && !win_sparse_ensure(s, 0u)) {
        p->last_error = 8u;
        return 0u;
    }
    if (commit) for (i = 0u; i < page_count; ++i) s->pages[i] = (uint16_t)protect;
    ++p->sparse_count;
    p->sparse_reserved += size;
    return base;
}

static uint64_t win_sparse_reserve(xxemul_windows *p, uint64_t wanted, uint64_t bytes, uint32_t protect, int commit)
{
    return win_sparse_reserve_ex(p, wanted, bytes, protect, commit, 0);
}
/* Maps a DLL at its own address. Returns 0 when that range is not available. */
static uint64_t win_sparse_map_image(xxemul_windows *p, uint64_t base, uint64_t bytes)
{
    uint32_t error = p->last_error;
    win_sparse *s;
    size_t i;
    if (!base || (base & (WIN_SPARSE_CHUNK - 1u)) || !win_sparse_reserve(p, base, bytes, 0x40u, 1)) {
        p->last_error = error;
        return 0u;
    }
    s = &p->sparse[p->sparse_count - 1u];
    s->flat = (uint8_t *)calloc(1u, (size_t)s->size);
    if (!s->flat) {
        win_sparse_release(p, s);
        return 0u;
    }
    for (i = 0u; i < (size_t)(s->size / WIN_SPARSE_CHUNK); ++i) s->chunks[i] = s->flat + i * (size_t)WIN_SPARSE_CHUNK;
    return base;
}
/* Host view of guest memory, or NULL when the range has no contiguous backing. */
static uint8_t *win_host_bytes(const xxemul_windows *p, uint64_t address, uint64_t size)
{
    const xxemul *e = p->emulator;
    size_t i;
    if (address >= e->region_address && size <= e->region_size && address - e->region_address <= e->region_size - size)
        return e->region_data + (size_t)(address - e->region_address);
    for (i = 0u; i < p->sparse_count; ++i) {
        const win_sparse *s = &p->sparse[i];
        if (s->flat && address >= s->base && size <= s->size && address - s->base <= s->size - size) return s->flat + (size_t)(address - s->base);
    }
    return NULL;
}
static int win_sparse_access(xxemul_windows *p, uint64_t address, uint64_t size, unsigned access, int fault)
{
    uint64_t page = address & ~UINT64_C(4095), last = address + size - 1u;
    if (last < address) return 0;
    for (;; page += 4096u) {
        win_sparse *s = win_sparse_find(p, page);
        uint16_t *protect = s ? win_sparse_page(s, (size_t)((page - s->base) / 4096u)) : NULL;
        uint32_t base = protect ? *protect & 0xffu : 0u;
        int allowed;
        if (protect && (*protect & 0x100u) && fault) {
            int grown = access == 8u ? -1 : win_stack_guard(p, s, s->base, page);
            if (grown > 0) {
                if (last - page < 4096u) return 1;
                continue;
            }
            if (grown < 0) {
                *protect = (uint16_t)(*protect & ~0x100u);
                p->emulator->windows_exception_code = 0x80000001u;
            }
        } else {
            if (access == 1u && (base == 8u || base == 0x80u)) {
                base >>= 1u;
                *protect = (uint16_t)((*protect & ~0xffu) | base | WIN_SPARSE_COPIED);
            }
            allowed = (base & (access == 1u ? 0x44u : access == 8u && p->memory_dep ? 0xf0u : 0xfeu)) != 0u;
            if (allowed) {
                if (last - page < 4096u) return 1;
                continue;
            }
        }
        if (fault) {
            p->emulator->fault_address = page < address ? address : page;
            p->emulator->fault_address_valid = 1;
            p->emulator->fault_access = (uint8_t)access;
        }
        return 0;
    }
}
/* Privileged copy for the core; page protection was checked by the caller. */
int xxemul_windows_sparse_copy(xxemul_windows *p, uint64_t address, void *buffer, size_t size, int write)
{
    uint8_t *bytes = (uint8_t *)buffer;
    uint64_t page, last;
    if (!p->sparse_count || !size || (last = address + size - 1u) < address) return 0;
    for (page = address & ~UINT64_C(4095);; page += 4096u) {
        win_sparse *s = win_sparse_find(p, page);
        if (!s || !win_sparse_protection(s, (size_t)((page - s->base) / 4096u))) return 0;
        if (last - page < 4096u) break;
    }
    while (size) {
        win_sparse *s = win_sparse_find(p, address);
        uint64_t offset = address - s->base;
        size_t within = (size_t)(offset % WIN_SPARSE_CHUNK), part = (size_t)WIN_SPARSE_CHUNK - within;
        uint8_t **chunk = &s->chunks[(size_t)(offset / WIN_SPARSE_CHUNK) - s->first_page / WIN_SPARSE_CHUNK_PAGES];
        if (part > size) part = size;
        if (write && !*chunk) {
            if (p->sparse_host_chunks >= WIN_SPARSE_MAX_HOST_CHUNKS || !(*chunk = (uint8_t *)calloc(1u, (size_t)WIN_SPARSE_CHUNK))) return 0;
            ++p->sparse_host_chunks;
        }
        if (write) memcpy(*chunk + within, bytes, part);
        else if (*chunk) memcpy(bytes, *chunk + within, part);
        else memset(bytes, 0, part);
        address += part;
        bytes += part;
        size -= part;
    }
    return 1;
}
static void win_sparse_decommit(xxemul_windows *p, win_sparse *s, size_t first, size_t last)
{
    size_t i, j;
    if (last <= s->first_page) return;
    first = first < s->first_page ? 0u : first - s->first_page;
    last -= s->first_page;
    for (i = first; i < last; ++i) {
        size_t chunk = i / WIN_SPARSE_CHUNK_PAGES;
        s->pages[i] = 0u;
        if (s->chunks[chunk]) memset(s->chunks[chunk] + (i % WIN_SPARSE_CHUNK_PAGES) * 4096u, 0, 4096u);
    }
    for (i = first / WIN_SPARSE_CHUNK_PAGES; i <= (last - 1u) / WIN_SPARSE_CHUNK_PAGES; ++i) {
        for (j = 0u; j < WIN_SPARSE_CHUNK_PAGES && !s->pages[i * WIN_SPARSE_CHUNK_PAGES + j]; ++j) {}
        if (j == WIN_SPARSE_CHUNK_PAGES) win_sparse_drop_chunk(p, s, i);
    }
}
/* Virtual* on an address inside an existing sparse reservation. */
static int win_sparse_api(xxemul_windows *p, win_sparse *s, const char *name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    int query = win_equal(name, "VirtualQuery"), release = win_equal(name, "VirtualFree") && (uint32_t)arg[2] == 0x8000u;
    uint64_t offset = arg[0] - s->base, size = query || release ? 1u : arg[1];
    size_t first, last, i;
    if (s->flat && win_equal(name, "VirtualFree")) {
        p->last_error = 87u; /* A mapped image is released by FreeLibrary only. */
        return 1;
    }
    if (win_equal(name, "VirtualFree") && (uint32_t)arg[2] == 0x4000u && !size) {
        if (offset) {
            p->last_error = 87u;
            return 1;
        }
        size = s->size;
    }
    if (!size || size > s->size - offset) {
        p->last_error = size ? 487u : 87u;
        return 1;
    }
    first = (size_t)(offset / 4096u);
    last = (size_t)((offset + size - 1u) / 4096u) + 1u;
    if (win_equal(name, "VirtualAlloc")) {
        uint32_t protect = (uint32_t)arg[3];
        if (((uint32_t)arg[2] & ~0x100000u) != 0x1000u) {
            p->last_error = 487u; /* Already reserved. */
            return 1;
        }
        if (!win_sparse_ensure(s, first)) {
            p->last_error = 8u;
            return 1;
        }
        for (i = first; i < last; ++i)
            *win_sparse_page(s, i) = (uint16_t)win_memory_page_protect(0x20000u, s->initial_protect, 0, protect);
        *result = s->base + (uint64_t)first * 4096u;
        return 1;
    }
    if (win_equal(name, "VirtualFree")) {
        if (release) {
            if (arg[1] || offset) {
                p->last_error = 87u;
                return 1;
            }
            win_sparse_release(p, s);
        } else if ((uint32_t)arg[2] == 0x4000u) {
            win_sparse_decommit(p, s, first, last);
        } else {
            p->last_error = 87u;
            return 1;
        }
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "VirtualProtect")) {
        uint32_t old;
        if (!win_memory_protect_valid((uint32_t)arg[2], s->flat ? 0x1000000u : 0x20000u, s->initial_protect)) {
            p->last_error = 87u;
            return 1;
        }
        for (i = first; i < last; ++i) {
            if (!win_sparse_protection(s, i)) {
                p->last_error = 487u;
                return 1;
            }
        }
        if (arg[3]) (void)xxemul_windows_memory_access(p, arg[3], 4u, 1u, 0);
        old = win_sparse_protection(s, first);
        if (!arg[3] || !xxemul_windows_memory_access(p, arg[3], 4u, 1u, 0) || !win_store(p, arg[3], 4u, old)) {
            p->last_error = 998u;
            return 1;
        }
        for (i = first; i < last; ++i) {
            uint16_t *page = win_sparse_page(s, i);
            uint16_t copied = *page & WIN_SPARSE_COPIED;
            *page = (uint16_t)(win_memory_page_protect(s->flat ? 0x1000000u : 0x20000u, s->initial_protect, copied != 0u, (uint32_t)arg[2]) | copied);
        }
        win_stack_note_protection(p, s->base, s->base + (uint64_t)last * 4096u, (uint32_t)arg[2]);
        *result = 1u;
        return 1;
    }
    if (win_equal(name, "VirtualLock") || win_equal(name, "VirtualUnlock")) {
        for (i = first; i < last; ++i) {
            if (!win_sparse_protection(s, i)) {
                p->last_error = 487u;
                return 1;
            }
        }
        *result = 1u;
        return 1;
    }
    if (query) {
        int wide = win_word_size(p->emulator) == 8u;
        uint32_t n = wide ? 48u : 28u, protect = win_sparse_protection(s, first), state = protect ? 0x1000u : 0x2000u;
        uint64_t address = s->base + (uint64_t)first * 4096u, length;
        uint32_t type = s->flat ? 0x1000000u : 0x20000u;
        uint64_t allocation = s->base;
        uint32_t initial = s->initial_protect;
        uint8_t out[48] = {0};
        if (s->flat && !protect) { /* The mapping is rounded up; the rest does not belong to the DLL. */
            state = 0x10000u;
            protect = 1u;
            type = initial = 0u;
            allocation = 0u;
        }
        if (arg[2] < n) {
            p->last_error = 24u; /* ERROR_BAD_LENGTH */
            return 1;
        }
        i = first < s->first_page ? s->first_page : first + 1u;
        for (; i < (size_t)(s->size / 4096u) && win_sparse_protection(s, i) == win_sparse_protection(s, first); ++i) {}
        length = (uint64_t)(i - first) * 4096u;
        if (!xxemul_windows_memory_access(p, arg[1], n, 1u, 0)) {
            p->last_error = 998u;
            return 1;
        }
        if (wide) {
            win_put64(out, address); win_put64(out + 8, allocation); win_put32(out + 16, initial); win_put64(out + 24, length);
            win_put32(out + 32, state); win_put32(out + 36, protect); win_put32(out + 40, type);
        } else {
            win_put32(out, (uint32_t)address); win_put32(out + 4, (uint32_t)allocation); win_put32(out + 8, initial);
            win_put32(out + 12, (uint32_t)length); win_put32(out + 16, state); win_put32(out + 20, protect); win_put32(out + 24, type);
        }
        if (!win_write(p, arg[1], out, n)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = n;
        return 1;
    }
    return 0;
}
