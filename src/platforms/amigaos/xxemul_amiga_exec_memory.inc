/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Exec lists have two overlapping sentinel nodes. The null longword at
 * list+4 is both the head's predecessor and the tail's successor. */
static void exec_insert(xxemul_amigaos *p, uint32_t list, uint32_t node, uint32_t previous)
{
    uint32_t next;
    if (!list || !node) return;
    if (!previous) previous = list;
    next = get_number(p, previous, 4);
    if (!next) return;
    store_number(p, node, next);
    store_number(p, node + 4, previous);
    store_number(p, next + 4, node);
    store_number(p, previous, node);
}

static void exec_add_tail(xxemul_amigaos *p, uint32_t list, uint32_t node)
{
    if (list) exec_insert(p, list, node, get_number(p, list + 8, 4));
}

static void exec_remove(xxemul_amigaos *p, uint32_t node)
{
    uint32_t next, previous;
    if (!node) return;
    next = get_number(p, node, 4);
    previous = get_number(p, node + 4, 4);
    if (!next || !previous) return;
    store_number(p, previous, next);
    store_number(p, next + 4, previous);
}

static uint32_t exec_rem_head(xxemul_amigaos *p, uint32_t list)
{
    const uint32_t node = list ? get_number(p, list, 4) : 0;
    if (!node || node == list + 4 || (uint64_t)node + 8 > p->e->region_size) return 0;
    exec_remove(p, node);
    return node;
}

static uint32_t exec_find_name(xxemul_amigaos *p, uint32_t start, uint32_t name)
{
    uint32_t node;
    size_t left = p->e->region_size / 8;
    if (!start || !name) return 0;
    node = get_number(p, start, 4);
    while (node && left-- && !p->terminal) {
        const uint32_t next = get_number(p, node, 4);
        uint32_t a, b = name;
        if (!next) break;
        a = get_number(p, node + 10, 4);
        if (a) {
            for (;;) {
                const uint32_t c = get_number(p, a++, 1);
                if (c != get_number(p, b++, 1) || p->terminal) break;
                if (!c) return node;
            }
        }
        node = next;
    }
    return 0;
}

static uint32_t exec_available(const xxemul_amigaos *p, uint32_t flags)
{
    const amiga_block *b;
    uint32_t size = 0;
    /* The emulator has one heap, usable as either CHIP or FAST memory. */
    if ((flags & 6u) == 6u) return 0;
    for (b = p->blocks; b; b = b->next) {
        if (b->used && !(flags & 0x80000u)) continue; /* MEMF_TOTAL */
        if (!(flags & 0x20000u)) size += b->size;
        else if (size < b->size) size = b->size; /* MEMF_LARGEST */
    }
    return size;
}

static uint32_t exec_type_of_mem(const xxemul_amigaos *p, uint32_t address)
{
    const amiga_block *b;
    if (address < EXEC_BASE || address >= p->e->region_size) return 0;
    for (b = p->blocks; b; b = b->next)
        if (b->used && address >= b->address && address - b->address < b->size) return b->attributes;
    return 5; /* public fast RAM */
}

/* A MemList starts with a 14-byte Node and a word-sized count. Each pair
 * of longwords holds attributes (replaced by the address) and size. */
static void exec_free_entry(xxemul_amigaos *p, uint32_t list)
{
    uint32_t count;
    if (!list) return;
    count = get_number(p, list + 14, 2);
    for (uint32_t i = 0; i < count && !p->terminal; ++i) release(p, get_number(p, list + 16 + 8 * i, 4));
    release(p, list);
}

static uint32_t exec_alloc_entry(xxemul_amigaos *p, uint32_t list)
{
    const uint32_t count = list ? get_number(p, list + 14, 2) : 0;
    const uint32_t result = allocate(p, 16 + 8 * count, 0x10001u);
    if (!result) return 0x80000001u;
    store_number(p, result + 12, count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t at = 16 + 8 * i;
        const uint32_t flags = get_number(p, list + at, 4), size = get_number(p, list + at + 4, 4);
        uint32_t address = allocate(p, size, flags);
        if (!address || p->terminal) {
            exec_free_entry(p, result);
            return 0x80000000u | flags;
        }
        store_number(p, result + at, address);
        store_number(p, result + at + 4, size);
    }
    return result;
}

/* Subdivide whole heap blocks (puddles) with the same aligned allocator.
 * Allocations above the pool threshold get a private block. */
typedef struct amiga_puddle {
    struct amiga_puddle *next;
    amiga_block first;
    int separate;
} amiga_puddle;

typedef struct amiga_pool {
    struct amiga_pool *next;
    amiga_puddle *puddles;
    uint32_t header, flags, size, threshold;
} amiga_pool;

static uint32_t exec_create_pool(xxemul_amigaos *p, uint32_t flags, uint32_t size, uint32_t threshold)
{
    amiga_pool *pool;
    if (threshold > size || size > UINT32_MAX - 7u) return 0;
    pool = calloc(1, sizeof(*pool));
    if (!pool) return 0;
    pool->header = allocate(p, 16, 0x10001u);
    if (!pool->header) { free(pool); return 0; }
    pool->flags = flags;
    pool->size = (size + 7u) & ~7u;
    pool->threshold = threshold;
    pool->next = p->pools;
    p->pools = pool;
    return pool->header;
}

static void exec_drop_puddle(xxemul_amigaos *p, amiga_puddle **slot)
{
    amiga_puddle *puddle = *slot;
    amiga_block *b = puddle->first.next;
    while (b) {
        amiga_block *next = b->next;
        free(b);
        b = next;
    }
    release(p, puddle->first.address);
    *slot = puddle->next;
    free(puddle);
}

static void exec_delete_pool(xxemul_amigaos *p, uint32_t header)
{
    amiga_pool **slot = &p->pools, *pool;
    while (*slot && (*slot)->header != header) slot = &(*slot)->next;
    pool = *slot;
    if (!pool) return;
    while (pool->puddles) exec_drop_puddle(p, &pool->puddles);
    release(p, header);
    *slot = pool->next;
    free(pool);
}

static uint32_t exec_alloc_pooled(xxemul_amigaos *p, uint32_t header, uint32_t size)
{
    amiga_pool *pool = p->pools;
    amiga_puddle *puddle;
    uint32_t address;
    while (pool && pool->header != header) pool = pool->next;
    if (!pool || !size || size > UINT32_MAX - 7u) return 0;
    if (size <= pool->threshold) {
        for (puddle = pool->puddles; puddle; puddle = puddle->next) {
            if (puddle->separate) continue;
            address = allocate_from(p, &puddle->first, size, pool->flags);
            if (address) return address;
        }
    }
    puddle = calloc(1, sizeof(*puddle));
    if (!puddle) return 0;
    puddle->separate = size > pool->threshold;
    puddle->first.size = puddle->separate ? (size + 7u) & ~7u : pool->size;
    puddle->first.address = allocate(p, puddle->first.size, pool->flags);
    if (!puddle->first.address) { free(puddle); return 0; }
    puddle->next = pool->puddles;
    pool->puddles = puddle;
    address = allocate_from(p, &puddle->first, size, pool->flags);
    if (!address) exec_drop_puddle(p, &pool->puddles);
    return address;
}

static void exec_free_pooled(xxemul_amigaos *p, uint32_t header, uint32_t address)
{
    amiga_pool *pool = p->pools;
    amiga_puddle **slot;
    while (pool && pool->header != header) pool = pool->next;
    if (!pool || !address) return;
    for (slot = &pool->puddles; *slot; slot = &(*slot)->next) {
        amiga_block *first = &(*slot)->first;
        if (address < first->address || address - first->address >= ((*slot)->separate ? first->size : pool->size)) continue;
        release_from(first, address);
        if (!first->used && !first->next) exec_drop_puddle(p, slot);
        return;
    }
}

/* The line-A trap runs between JSR and RTS. Move only the return address
 * and record the caller's SP as it will be after RTS. */
static void exec_stack_swap(xxemul_amigaos *p, uint32_t at)
{
    xxemul_m68k_state *r = &p->e->m68k;
    const uint32_t task = get_number(p, EXEC_BASE + 276, 4);
    uint32_t lower, upper, top, old;
    if (!at) return;
    lower = get_number(p, at, 4);
    upper = get_number(p, at + 4, 4);
    top = get_number(p, at + 8, 4);
    if (lower >= upper || top < 4 || top - 4 < lower || top > upper || upper > p->e->region_size || (top & 1u)) return;
    old = r->a[7];
    if (!store_number(p, top - 4, get_number(p, old, 4))) return;
    store_number(p, at, get_number(p, task + 58, 4));
    store_number(p, at + 4, get_number(p, task + 62, 4));
    store_number(p, at + 8, old + 4);
    store_number(p, task + 58, lower);
    store_number(p, task + 62, upper);
    r->a[7] = r->usp = top - 4;
}
