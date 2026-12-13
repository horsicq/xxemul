/* SPDX-License-Identifier: MIT */
#include "xxemul_os2_suballoc.h"
#include <stdlib.h>

/* Private single-process pools only. Shared attachment is explicitly not
 * supported. OS/2 rounds pool sizes down and block sizes up to 8 bytes and
 * reserves 64 bytes at the beginning for control information. */
enum { OK = 0, NO_MEMORY = 8, NOT_SUPPORTED = 50, INVALID = 87, SHRINK = 310,
       SUB_NOMEM = 311, SUB_OVERLAP = 312, SUB_CORRUPTED = 532,
       FLAG_INIT = 1, FLAG_GROW = 2, FLAG_SPARSE = 4, FLAG_SERIALIZE = 8 };
typedef struct span { uint32_t offset, size; int available; struct span *next; } span;
struct xxemul_os2_subpool { uint32_t base, size, flags; span *spans; struct xxemul_os2_subpool *next; };

static xxemul_os2_subpool *find(xxemul_os2_suballoc *state, uint32_t base)
{
    xxemul_os2_subpool *p = state ? state->pools : NULL;
    while (p && p->base != base) p = p->next;
    return p;
}
static void free_spans(span *item) { while (item) { span *next = item->next; free(item); item = next; } }
void xxemul_os2_suballoc_destroy(xxemul_os2_suballoc *state)
{
    if (!state) return;
    while (state->pools) { xxemul_os2_subpool *p = state->pools; state->pools = p->next; free_spans(p->spans); free(p); }
}
unsigned xxemul_os2_suballoc_set(xxemul_os2_suballoc *state, uint32_t base, uint32_t object_size, uint32_t flags, uint32_t size)
{
    xxemul_os2_subpool *p;
    span *s;
    if (!state || !base || (base & 7u) || (flags & ~(FLAG_INIT | FLAG_GROW | FLAG_SPARSE | FLAG_SERIALIZE))) return INVALID;
    size &= ~7u;
    if (size < 72u || size > object_size || (uint64_t)base + size > UINT32_MAX) return INVALID;
    p = find(state, base);
    /* A process cannot manage overlapping guest regions as independent pools. */
    for (xxemul_os2_subpool *other = state->pools; other; other = other->next)
        if (other != p && (uint64_t)base < (uint64_t)other->base + other->size &&
            (uint64_t)other->base < (uint64_t)base + size) return INVALID;
    if (flags & FLAG_GROW) {
        if (!p || ((flags ^ p->flags) & FLAG_SPARSE)) return INVALID;
        if (size < p->size) return SHRINK;
        if (size == p->size) return OK;
        s = p->spans;
        while (s->next) s = s->next;
        if (s->available) s->size += size - p->size;
        else {
            span *added = (span *)malloc(sizeof(*added));
            if (!added) return NO_MEMORY;
            *added = (span){p->size, size - p->size, 1, NULL};
            s->next = added;
        }
        p->size = size;
        return OK;
    }
    if (!(flags & FLAG_INIT)) return NOT_SUPPORTED; /* Shared attach. */
    if (p) return INVALID;
    p = (xxemul_os2_subpool *)malloc(sizeof(*p));
    if (!p) return NO_MEMORY;
    s = (span *)malloc(sizeof(*s));
    if (!s) { free(p); return NO_MEMORY; }
    *s = (span){64u, size - 64u, 1, NULL};
    *p = (xxemul_os2_subpool){base, size, flags, s, state->pools};
    state->pools = p;
    return OK;
}
unsigned xxemul_os2_suballoc_alloc(xxemul_os2_suballoc *state, uint32_t base, uint32_t size, uint32_t *address)
{
    xxemul_os2_subpool *p = find(state, base);
    if (!p || !address || !size || size > UINT32_MAX - 7u) return INVALID;
    size = (size + 7u) & ~7u;
    for (span *s = p->spans; s; s = s->next) {
        if (!s->available || s->size < size) continue;
        if (s->size > size) {
            span *tail = (span *)malloc(sizeof(*tail));
            if (!tail) return SUB_NOMEM;
            *tail = (span){s->offset + size, s->size - size, 1, s->next};
            s->next = tail;
            s->size = size;
        }
        s->available = 0;
        *address = p->base + s->offset;
        return OK;
    }
    return SUB_NOMEM;
}
unsigned xxemul_os2_suballoc_free(xxemul_os2_suballoc *state, uint32_t base, uint32_t address, uint32_t size)
{
    xxemul_os2_subpool *p = find(state, base);
    span *prev = NULL;
    if (!p || !size || size > UINT32_MAX - 7u || address < base) return INVALID;
    size = (size + 7u) & ~7u;
    for (span *s = p->spans; s; prev = s, s = s->next) {
        uint64_t requested_offset = (uint64_t)address - base;
        if (s->available && requested_offset < (uint64_t)s->offset + s->size &&
            (uint64_t)s->offset < requested_offset + size) return SUB_OVERLAP;
        if (s->offset != address - base) continue;
        if (s->size != size) return INVALID;
        s->available = 1;
        if (s->next && s->next->available) { span *next = s->next; s->size += next->size; s->next = next->next; free(next); }
        if (prev && prev->available) { prev->size += s->size; prev->next = s->next; free(s); }
        return OK;
    }
    return INVALID;
}
unsigned xxemul_os2_suballoc_unset(xxemul_os2_suballoc *state, uint32_t base)
{
    xxemul_os2_subpool **link;
    if (!state) return INVALID;
    for (link = &state->pools; *link; link = &(*link)->next) {
        if ((*link)->base == base) { xxemul_os2_subpool *p = *link; *link = p->next; free_spans(p->spans); free(p); return OK; }
    }
    return SUB_CORRUPTED;
}
