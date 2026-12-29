/* Hash index over the static export-name tables. The tables are searched for
 * every known name of every loaded module, so a linear scan makes process start
 * quadratic. The index is built once per host process and is read-only later;
 * each lookup returns exactly what the first-match linear scan returned. */
#if defined(_MSC_VER)
#include <intrin.h>
#define WIN_INDEX_LOAD(p) ReadAcquire(p)
#define WIN_INDEX_STORE(p, v) (void)_InterlockedExchange((p), (v))
#define WIN_INDEX_CLAIM(p) (_InterlockedCompareExchange((p), 1L, 0L) == 0L)
#else
#define WIN_INDEX_LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define WIN_INDEX_STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
static int win_index_claim(volatile long *state)
{
    long expected = 0L;
    return __atomic_compare_exchange_n(state, &expected, 1L, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
#define WIN_INDEX_CLAIM(p) win_index_claim(p)
#endif

#define WIN_INDEX_COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define WIN_INDEX_BUCKETS 8192u
#define WIN_INDEX_MODULES 256u
#define WIN_INDEX_NAMES                                                                                                      \
    (WIN_INDEX_COUNT(win_catalogue_exports) + WIN_INDEX_COUNT(win_explicit_exports) + WIN_INDEX_COUNT(win_export_names) +    \
     WIN_INDEX_COUNT(win_extra_export_names) + WIN_INDEX_COUNT(win_crt_names))

enum { WIN_INDEX_CATALOGUE, WIN_INDEX_EXPLICIT, WIN_INDEX_EXPORT, WIN_INDEX_EXTRA, WIN_INDEX_CRT };

typedef struct win_index_entry {
    const char *name;
    const char *owner; /* win_export_owner_search(name) */
    const win_catalogue_export *catalogue; /* first exact catalogue match */
    uint32_t hash;     /* of the case-folded name */
    uint32_t next;     /* entry number plus one, in table order */
    uint32_t position; /* index in the source table */
    uint8_t kind;
} win_index_entry;

static win_index_entry win_index_entries[WIN_INDEX_NAMES];
static uint32_t win_index_heads[WIN_INDEX_BUCKETS];
static struct {
    const char *name;
    uint8_t catalogue, explicit_module, strict;
} win_index_modules[WIN_INDEX_MODULES];
static size_t win_index_module_count, win_index_entry_count;
static volatile long win_index_state; /* 0 empty, 1 being built, 2 names usable, 3 owners usable */

static const char *win_export_owner_search(const char *name);
static const win_index_entry *win_index_find(const char *name, int kind, const win_index_entry *previous);

static uint32_t win_name_hash(const char *name)
{
    uint32_t hash = UINT32_C(2166136261);
    for (; *name != '\0'; ++name) hash = (hash ^ win_fold(*name)) * UINT32_C(16777619);
    return hash;
}

static size_t win_index_add_module(const char *name, int kind, int strict, size_t previous)
{
    size_t i = previous;
    /* Most adjacent catalogue entries belong to the same module. */
    if (i >= win_index_module_count || win_index_modules[i].name != name) {
        for (i = 0u; i < win_index_module_count; ++i)
            if (win_equal(win_index_modules[i].name, name)) break;
    }
    if (i == WIN_INDEX_MODULES) return i; /* reported by win_index_ready */
    if (i == win_index_module_count) {
        win_index_modules[i].name = name;
        ++win_index_module_count;
    }
    if (kind == WIN_INDEX_CATALOGUE) win_index_modules[i].catalogue = 1u;
    else win_index_modules[i].explicit_module = 1u;
    if (strict) win_index_modules[i].strict = 1u;
    return i;
}

/* Returns 0 while another thread builds the index; the caller then scans the
 * tables itself, so no thread ever waits. */
static int win_index_ready(void)
{
    size_t i, count = 0u, previous = WIN_INDEX_MODULES;
    if (WIN_INDEX_LOAD(&win_index_state) >= 2L) return 1;
    if (!WIN_INDEX_CLAIM(&win_index_state)) return 0;
#define WIN_INDEX_ADD(array, label, expression)              \
    for (i = 0u; i < WIN_INDEX_COUNT(array); ++i) {          \
        const char *text = expression;                       \
        if (!text) continue;                                 \
        win_index_entries[count].name = text;                \
        win_index_entries[count].position = (uint32_t)i;     \
        win_index_entries[count].kind = (uint8_t)(label);    \
        win_index_entries[count++].hash = win_name_hash(text); \
    }
    WIN_INDEX_ADD(win_catalogue_exports, WIN_INDEX_CATALOGUE, win_catalogue_exports[i].name)
    WIN_INDEX_ADD(win_explicit_exports, WIN_INDEX_EXPLICIT, win_explicit_exports[i].name)
    WIN_INDEX_ADD(win_export_names, WIN_INDEX_EXPORT, win_export_names[i])
    WIN_INDEX_ADD(win_extra_export_names, WIN_INDEX_EXTRA, win_extra_export_names[i])
    WIN_INDEX_ADD(win_crt_names, WIN_INDEX_CRT, win_crt_names[i])
#undef WIN_INDEX_ADD
    /* Insert backwards so that every chain runs in table order. */
    for (i = count; i > 0u; --i) {
        uint32_t *head = &win_index_heads[win_index_entries[i - 1u].hash & (WIN_INDEX_BUCKETS - 1u)];
        win_index_entries[i - 1u].next = *head;
        *head = (uint32_t)i;
    }
    for (i = 0u; i < WIN_INDEX_COUNT(win_catalogue_exports); ++i)
        previous = win_index_add_module(win_catalogue_exports[i].module, WIN_INDEX_CATALOGUE, 0, previous);
    for (i = 0u; i < WIN_INDEX_COUNT(win_explicit_exports); ++i)
        previous = win_index_add_module(win_explicit_exports[i].module, WIN_INDEX_EXPLICIT, win_explicit_exports[i].strict_module, previous);
    if (win_index_module_count >= WIN_INDEX_MODULES) return 0; /* table too small: keep the scans */
    WIN_INDEX_STORE(&win_index_state, 2L);
    for (i = 0u; i < count; ++i) {
        win_index_entry *entry = &win_index_entries[i];
        const win_index_entry *catalogue = win_index_find(entry->name, WIN_INDEX_CATALOGUE, NULL);
        entry->catalogue = catalogue ? &win_catalogue_exports[catalogue->position] : NULL;
        entry->owner = win_export_owner_search(entry->name);
    }
    win_index_entry_count = count;
    WIN_INDEX_STORE(&win_index_state, 3L);
    return 1;
}

/* First entry spelled exactly like name, of the given kind (any if negative),
 * after previous. */
static const win_index_entry *win_index_find(const char *name, int kind, const win_index_entry *previous)
{
    uint32_t hash = previous ? previous->hash : win_name_hash(name);
    uint32_t at = previous ? previous->next : win_index_heads[hash & (WIN_INDEX_BUCKETS - 1u)];
    for (; at != 0u; at = win_index_entries[at - 1u].next) {
        const win_index_entry *entry = &win_index_entries[at - 1u];
        if (entry->hash == hash && (kind < 0 || entry->kind == kind) && strcmp(entry->name, name) == 0) return entry;
    }
    return NULL;
}

/* 0 when some table spells the name exactly, 1 when only its case differs. */
static int win_index_case_mismatch(const char *name)
{
    uint32_t hash = win_name_hash(name), at;
    int folded = 0;
    for (at = win_index_heads[hash & (WIN_INDEX_BUCKETS - 1u)]; at != 0u; at = win_index_entries[at - 1u].next) {
        if (win_index_entries[at - 1u].hash != hash) continue;
        if (strcmp(name, win_index_entries[at - 1u].name) == 0) return 0;
        if (win_equal(name, win_index_entries[at - 1u].name)) folded = 1;
    }
    return folded;
}
