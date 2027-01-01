/* Index of the guest heap records. The records stay the only truth: the index
 * is rebuilt from them whenever "valid" is zero. It holds the live records by
 * address, the reusable blocks by (capacity, record number), by start and by
 * end, and the numbers of neutral records. */
#define WIN_HEAP_LARGE_BLOCK 0x7f000u
#define WIN_HEAP_SMALL_OUTSIDE 4096u /* Each takes 64 KiB of addresses. */

typedef struct win_heap_map_entry {
    uint64_t key; /* zero marks an unused entry */
    size_t value;
} win_heap_map_entry;

typedef struct win_heap_map {
    win_heap_map_entry *entries;
    size_t capacity, count;
} win_heap_map;

typedef struct win_heap_node {
    size_t left, right; /* record number plus one */
    uint64_t priority;
} win_heap_node;

struct win_heap_index {
    win_heap_map live, start, end;
    win_heap_node *nodes;
    size_t *neutral, *fresh; /* a binary heap, and blocks freed since the last merge */
    size_t node_capacity, neutral_count, neutral_capacity, fresh_count, fresh_capacity, root;
    int valid;
};

static uint64_t win_heap_mix(uint64_t value)
{
    value += UINT64_C(0x9e3779b97f4a7c15);
    value = (value ^ (value >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

static size_t win_heap_map_slot(const win_heap_map *map, uint64_t key)
{
    size_t slot = (size_t)win_heap_mix(key) & (map->capacity - 1u);
    while (map->entries[slot].key && map->entries[slot].key != key) slot = (slot + 1u) & (map->capacity - 1u);
    return slot;
}

static int win_heap_map_get(const win_heap_map *map, uint64_t key, size_t *value)
{
    if (!map->capacity || !key) return 0;
    const win_heap_map_entry *entry = &map->entries[win_heap_map_slot(map, key)];
    if (!entry->key) return 0;
    *value = entry->value;
    return 1;
}

static int win_heap_map_put(win_heap_map *map, uint64_t key, size_t value)
{
    if (!key) return 0;
    if (map->count >= map->capacity / 2u) {
        win_heap_map grown = {NULL, map->capacity ? map->capacity * 2u : 256u, map->count};
        if (grown.capacity > SIZE_MAX / 2u / sizeof(*grown.entries)) return 0;
        grown.entries = (win_heap_map_entry *)calloc(grown.capacity, sizeof(*grown.entries));
        if (!grown.entries) return 0;
        for (size_t i = 0u; i < map->capacity; ++i)
            if (map->entries[i].key) grown.entries[win_heap_map_slot(&grown, map->entries[i].key)] = map->entries[i];
        free(map->entries);
        *map = grown;
    }
    win_heap_map_entry *entry = &map->entries[win_heap_map_slot(map, key)];
    if (!entry->key) ++map->count;
    entry->key = key;
    entry->value = value;
    return 1;
}

static void win_heap_map_remove(win_heap_map *map, uint64_t key)
{
    if (!map->capacity || !key) return;
    size_t hole = win_heap_map_slot(map, key), slot = hole;
    if (!map->entries[hole].key) return;
    --map->count;
    for (;;) {
        slot = (slot + 1u) & (map->capacity - 1u);
        if (!map->entries[slot].key) break;
        const size_t home = (size_t)win_heap_mix(map->entries[slot].key) & (map->capacity - 1u);
        if (((slot - home) & (map->capacity - 1u)) < ((slot - hole) & (map->capacity - 1u))) continue;
        map->entries[hole] = map->entries[slot];
        hole = slot;
    }
    map->entries[hole].key = 0u;
}

/* Free executable blocks sort after all ordinary ones. */
static uint64_t win_heap_key(const win_allocation *entry)
{
    return entry->capacity | (uint64_t)entry->executable << 63;
}

/* The reusable blocks form a treap ordered by this key, then record number. */
static int win_heap_before(const xxemul_windows *process, size_t node, uint64_t key, size_t index)
{
    const uint64_t own = win_heap_key(win_allocation_at(process, node - 1u));
    return own < key || (own == key && node - 1u < index);
}

static void win_heap_split(const xxemul_windows *process, win_heap_node *nodes, size_t root,
                           uint64_t key, size_t index, size_t *lower, size_t *upper)
{
    while (root) {
        if (win_heap_before(process, root, key, index)) {
            *lower = root;
            lower = &nodes[root - 1u].right;
            root = *lower;
        } else {
            *upper = root;
            upper = &nodes[root - 1u].left;
            root = *upper;
        }
    }
    *lower = *upper = 0u;
}

static void win_heap_tree_insert(xxemul_windows *process, struct win_heap_index *heap, size_t index)
{
    const uint64_t key = win_heap_key(win_allocation_at(process, index));
    win_heap_node *node = &heap->nodes[index];
    size_t *link = &heap->root;
    node->priority = win_heap_mix(index);
    while (*link && heap->nodes[*link - 1u].priority >= node->priority)
        link = win_heap_before(process, *link, key, index) ? &heap->nodes[*link - 1u].right : &heap->nodes[*link - 1u].left;
    win_heap_split(process, heap->nodes, *link, key, index, &node->left, &node->right);
    *link = index + 1u;
}

static void win_heap_tree_remove(xxemul_windows *process, struct win_heap_index *heap, size_t index)
{
    const uint64_t key = win_heap_key(win_allocation_at(process, index));
    size_t *link = &heap->root;
    while (*link && *link != index + 1u)
        link = win_heap_before(process, *link, key, index) ? &heap->nodes[*link - 1u].right : &heap->nodes[*link - 1u].left;
    if (!*link) return;
    size_t left = heap->nodes[index].left, right = heap->nodes[index].right;
    while (left && right) {
        if (heap->nodes[left - 1u].priority > heap->nodes[right - 1u].priority) {
            *link = left;
            link = &heap->nodes[left - 1u].right;
            left = *link;
        } else {
            *link = right;
            link = &heap->nodes[right - 1u].left;
            right = *link;
        }
    }
    *link = left ? left : right;
}

static int win_heap_list_push(size_t **list, size_t *count, size_t *capacity, size_t value)
{
    if (*count == *capacity) {
        const size_t grown = *capacity ? *capacity * 2u : 64u;
        if (grown > SIZE_MAX / 2u / sizeof(**list)) return 0;
        size_t *moved = (size_t *)realloc(*list, grown * sizeof(**list));
        if (!moved) return 0;
        *list = moved;
        *capacity = grown;
    }
    (*list)[(*count)++] = value;
    return 1;
}

static int win_heap_neutral_push(struct win_heap_index *heap, size_t index)
{
    if (!win_heap_list_push(&heap->neutral, &heap->neutral_count, &heap->neutral_capacity, index)) return 0;
    size_t child = heap->neutral_count - 1u;
    while (child && heap->neutral[(child - 1u) / 2u] > index) {
        heap->neutral[child] = heap->neutral[(child - 1u) / 2u];
        child = (child - 1u) / 2u;
    }
    heap->neutral[child] = index;
    return 1;
}

static void win_heap_neutral_pop(struct win_heap_index *heap)
{
    const size_t last = heap->neutral[--heap->neutral_count];
    size_t parent = 0u, child;
    while ((child = parent * 2u + 1u) < heap->neutral_count) {
        if (child + 1u < heap->neutral_count && heap->neutral[child + 1u] < heap->neutral[child]) ++child;
        if (heap->neutral[child] >= last) break;
        heap->neutral[parent] = heap->neutral[child];
        parent = child;
    }
    if (heap->neutral_count) heap->neutral[parent] = last;
}

static int win_heap_free_insert(xxemul_windows *process, struct win_heap_index *heap, size_t index)
{
    const win_allocation *entry = win_allocation_at(process, index);
    if (index >= heap->node_capacity) {
        size_t capacity = heap->node_capacity ? heap->node_capacity : 256u;
        while (capacity <= index) capacity *= 2u;
        if (capacity > SIZE_MAX / 2u / sizeof(*heap->nodes)) return 0;
        win_heap_node *nodes = (win_heap_node *)realloc(heap->nodes, capacity * sizeof(*nodes));
        if (!nodes) return 0;
        heap->nodes = nodes;
        heap->node_capacity = capacity;
    }
    if (!win_heap_map_put(&heap->start, entry->address, index) ||
        !win_heap_map_put(&heap->end, entry->address + entry->capacity, index)) return 0;
    win_heap_tree_insert(process, heap, index);
    return 1;
}

static void win_heap_free_remove(xxemul_windows *process, struct win_heap_index *heap, size_t index)
{
    const win_allocation *entry = win_allocation_at(process, index);
    win_heap_tree_remove(process, heap, index);
    win_heap_map_remove(&heap->start, entry->address);
    win_heap_map_remove(&heap->end, entry->address + entry->capacity);
}

static void win_heap_index_destroy(xxemul_windows *process)
{
    struct win_heap_index *heap = process->heap_index;
    if (!heap) return;
    free(heap->live.entries);
    free(heap->start.entries);
    free(heap->end.entries);
    free(heap->nodes);
    free(heap->neutral);
    free(heap->fresh);
    free(heap);
    process->heap_index = NULL;
}

static struct win_heap_index *win_heap_index_sync(xxemul_windows *process)
{
    struct win_heap_index *heap = process->heap_index;
    if (heap && heap->valid) return heap;
    win_heap_index_destroy(process);
    heap = (struct win_heap_index *)calloc(1u, sizeof(*heap));
    if (!heap) return NULL;
    process->heap_index = heap;
    for (size_t i = 0u; i < process->allocation_count; ++i) {
        const win_allocation *entry = win_allocation_at(process, i);
        int stored = 1;
        if (entry->live) stored = !entry->address || win_heap_map_put(&heap->live, entry->address, i);
        else if (entry->virtual_memory) continue;
        else if (!entry->capacity) stored = win_heap_neutral_push(heap, i);
        else if (entry->address)
            stored = win_heap_free_insert(process, heap, i) &&
                     win_heap_list_push(&heap->fresh, &heap->fresh_count, &heap->fresh_capacity, i);
        if (!stored) {
            win_heap_index_destroy(process);
            return NULL;
        }
    }
    heap->valid = 1;
    return heap;
}

/* For code that changes records without the functions below. */
static void win_heap_index_drop(xxemul_windows *process)
{
    if (process->heap_index) process->heap_index->valid = 0;
}

/* A record that just became live outside win_heap_alloc(). */
static void win_heap_index_note(xxemul_windows *process, size_t index)
{
    struct win_heap_index *heap = process->heap_index;
    if (heap && heap->valid && !win_heap_map_put(&heap->live, win_allocation_at(process, index)->address, index)) heap->valid = 0;
}

static void win_allocation_release(xxemul_windows *process, win_allocation *entry)
{
    struct win_heap_index *heap = process->heap_index;
    size_t index;
    if (!entry->live) return;
    entry->live = 0u;
    if (entry->outside) { /* Gives its address range back; the record becomes neutral. */
        win_sparse *range = win_sparse_find(process, entry->address);
        if (range) win_sparse_release(process, range);
        if (heap && heap->valid) {
            if (win_heap_map_get(&heap->live, entry->address, &index) && win_allocation_at(process, index) == entry) {
                win_heap_map_remove(&heap->live, entry->address);
                if (!win_heap_neutral_push(heap, index)) heap->valid = 0;
            } else heap->valid = 0;
        }
        entry->address = entry->size = entry->capacity = entry->heap_owner = 0u;
        entry->outside = 0u;
        return;
    }
    if (!heap || !heap->valid) return;
    if (!win_heap_map_get(&heap->live, entry->address, &index) || win_allocation_at(process, index) != entry) {
        heap->valid = 0;
        return;
    }
    win_heap_map_remove(&heap->live, entry->address);
    if (entry->virtual_memory) return;
    if (!entry->capacity || !win_heap_free_insert(process, heap, index) ||
        !win_heap_list_push(&heap->fresh, &heap->fresh_count, &heap->fresh_capacity, index)) heap->valid = 0;
}

/* Merge runs of adjacent free heap blocks into their lowest neighbor. Growing
 * realloc loops otherwise defeat the best-fit reuse: every dead block is
 * slightly smaller than the next request, so the cursor bumps forever.
 * Absorbed records are neutralized, never removed: callers may hold record
 * pointers across allocations. Only blocks freed since the last merge can have
 * a free neighbor. */
static int win_heap_coalesce(xxemul_windows *process, struct win_heap_index *heap)
{
    while (heap->fresh_count) {
        size_t index = heap->fresh[--heap->fresh_count], other;
        win_allocation *entry = win_allocation_at(process, index);
        if (entry->live || entry->virtual_memory || !entry->capacity || !entry->address) continue;
        for (;;) {
            size_t lower = index;
            if (!win_heap_map_get(&heap->start, entry->address + entry->capacity, &other) ||
                win_allocation_at(process, other)->executable != entry->executable) {
                if (!win_heap_map_get(&heap->end, entry->address, &lower) ||
                    win_allocation_at(process, lower)->executable != entry->executable) break;
                other = index;
            }
            win_allocation *low = win_allocation_at(process, lower), *high = win_allocation_at(process, other);
            win_heap_free_remove(process, heap, lower);
            win_heap_free_remove(process, heap, other);
            low->capacity += high->capacity;
            high->address = high->capacity = high->size = high->heap_owner = 0u;
            high->executable = 0u;
            if (!win_heap_free_insert(process, heap, lower) || !win_heap_neutral_push(heap, other)) return 0;
            index = lower;
            entry = low;
        }
    }
    return 1;
}

static int win_heap_add_free(xxemul_windows *process, struct win_heap_index *heap, uint64_t address, uint64_t capacity, int executable)
{
    size_t slot = process->allocation_count;
    win_allocation *entry;
    if (!capacity) return 1;
    if (heap->neutral_count) {
        slot = heap->neutral[0];
        entry = win_allocation_at(process, slot);
        win_heap_neutral_pop(heap);
    } else if (!(entry = win_allocation_append(process))) return 0;
    *entry = (win_allocation){.address = address, .capacity = capacity, .executable = executable != 0};
    return win_heap_free_insert(process, heap, slot) &&
           win_heap_list_push(&heap->fresh, &heap->fresh_count, &heap->fresh_capacity, slot);
}

static int win_heap_executable_chunk(xxemul_windows *process, uint64_t rounded);

static uint64_t win_heap_alloc_from(xxemul_windows *process, uint64_t size, int executable)
{
    if (size == 0u) size = 1u;
    if (size > UINT64_MAX - 15u) return 0u;
    const uint64_t rounded = (size + 15u) & ~UINT64_C(15);
    struct win_heap_index *heap = win_heap_index_sync(process);
    if (!heap) return 0u;
retry:;
    int neutral = heap->neutral_count != 0u;
    size_t slot = neutral ? heap->neutral[0] : 0u;
    for (unsigned attempt = 0u; attempt < 2u; ++attempt) {
        size_t node = heap->root, best = 0u;
        while (node) {
            if (win_heap_key(win_allocation_at(process, node - 1u)) >= (rounded | (uint64_t)(executable != 0) << 63)) {
                best = node;
                node = heap->nodes[node - 1u].left;
            } else node = heap->nodes[node - 1u].right;
        }
        if (best && win_allocation_at(process, best - 1u)->executable == (executable != 0)) {
            win_allocation *entry = win_allocation_at(process, best - 1u);
            win_heap_free_remove(process, heap, best - 1u);
            *entry = (win_allocation){.address = entry->address, .size = size, .capacity = entry->capacity,
                                      .heap_owner = 0x400u, .live = 1u, .executable = executable != 0};
            if (!win_heap_map_put(&heap->live, entry->address, best - 1u)) heap->valid = 0;
            if (executable) { /* Its blocks come from larger pieces. */
                const uint64_t rest = entry->capacity - rounded;
                entry->capacity = rounded;
                if (!win_heap_add_free(process, heap, entry->address + rounded, rest, 1)) heap->valid = 0;
            }
            return entry->address;
        }
        if (attempt == 0u && !win_heap_coalesce(process, heap)) {
            heap->valid = 0;
            return 0u;
        }
    }
    if (executable) {
        if (!win_heap_executable_chunk(process, rounded) || !(heap = win_heap_index_sync(process))) return 0u;
        goto retry;
    }
    if (rounded > process->heap_limit - process->heap_cursor) return 0u;
    if (!neutral && heap->neutral_count) {
        neutral = 1;
        slot = heap->neutral[0];
    }
    win_allocation *entry;
    if (neutral) {
        entry = win_allocation_at(process, slot);
        if (heap->neutral[0] == slot) win_heap_neutral_pop(heap);
        else heap->valid = 0; /* merging produced a lower record number */
    } else {
        slot = process->allocation_count;
        entry = win_allocation_append(process);
        if (!entry) return 0u;
    }
    *entry = (win_allocation){.address = process->heap_cursor, .size = size, .capacity = rounded, .heap_owner = 0x400u, .live = 1u};
    process->heap_cursor += rounded;
    if (!win_heap_map_put(&heap->live, entry->address, slot)) heap->valid = 0;
    return entry->address;
}

static uint64_t win_heap_alloc(xxemul_windows *process, uint64_t size)
{
    return win_heap_alloc_from(process, size, 0);
}

/* Moves whole pages from the ordinary heap to the executable one. They stay
 * there, as the free memory of an executable heap does on Windows. */
static int win_heap_executable_chunk(xxemul_windows *process, uint64_t rounded)
{
    if (rounded > process->emulator->region_size) return 0;
    const uint64_t need = (rounded + 4095u) & ~UINT64_C(4095);
    uint64_t size = need < 0x10000u ? 0x10000u : need, address = win_heap_alloc(process, size + 4096u);
    size_t index;
    if (!address && size != need) address = win_heap_alloc(process, (size = need) + 4096u);
    struct win_heap_index *heap = address ? win_heap_index_sync(process) : NULL;
    if (!heap || !win_heap_map_get(&heap->live, address, &index)) return 0;
    win_allocation *entry = win_allocation_at(process, index);
    const uint64_t base = (address + 4095u) & ~UINT64_C(4095), end = address + entry->capacity;
    win_heap_map_remove(&heap->live, address);
    *entry = (win_allocation){0};
    if (!win_heap_neutral_push(heap, index) || !win_heap_add_free(process, heap, address, base - address, 0) ||
        !win_heap_add_free(process, heap, base, size, 1) || !win_heap_add_free(process, heap, base + size, end - base - size, 0)) {
        heap->valid = 0;
        return 0;
    }
    win_memory_heap_execute(process, base, size);
    return 1;
}

/* Memory that the program itself asks for. Windows takes large heap blocks from
 * VirtualAlloc. Here that is the way out when the flat region has no room for a
 * block: it then lives outside region_data and starts zeroed. */
static uint64_t win_program_heap_alloc(xxemul_windows *process, uint64_t size, int executable)
{
    if (!size) size = 1u;
    const uint64_t address = win_heap_alloc_from(process, size, executable);
    if (address || size > UINT64_MAX - 4095u || !win_heap_index_sync(process)) return address;
    if (size < WIN_HEAP_LARGE_BLOCK && process->sparse_count >= WIN_HEAP_SMALL_OUTSIDE) return 0u;
    win_allocation *entry = win_allocation_append(process);
    if (!entry) return 0u;
    const uint32_t error = process->last_error;
    const uint64_t base = win_sparse_reserve(process, 0u, size, executable ? 0x40u : 4u, 1);
    process->last_error = error;
    if (!base) {
        win_heap_index_drop(process); /* The empty record is neutral. */
        return 0u;
    }
    *entry = (win_allocation){.address = base, .size = size, .capacity = (size + 4095u) & ~UINT64_C(4095),
                              .heap_owner = 0x400u, .live = 1u, .outside = 1u};
    win_heap_index_note(process, process->allocation_count - 1u);
    return base;
}

/* Made with HEAP_CREATE_ENABLE_EXECUTE. */
static int win_heap_executable(const xxemul_windows *process, uint64_t owner)
{
    return owner != 0x400u && process->handles[owner - 0x100u].mapping_protect == 0x40u;
}

static win_allocation *win_find_allocation(xxemul_windows *process, uint64_t address)
{
    size_t index;
    const struct win_heap_index *heap = win_heap_index_sync(process);
    if (!heap) return NULL;
    return win_heap_map_get(&heap->live, address, &index) ? win_allocation_at(process, index) : NULL;
}
