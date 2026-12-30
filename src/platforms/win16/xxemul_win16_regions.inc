/* SPDX-License-Identifier: MIT */
/* Rectangles need only a bounding box. Complex regions store disjoint,
 * half-open horizontal spans in (y, x) order. Selection and SaveDC retain
 * a snapshot, independent of later CombineRgn or DeleteObject calls. */
enum { NULL_REGION = 1, SIMPLE_REGION = 2, COMPLEX_REGION = 3 };
enum { REGION_AND = 1, REGION_OR = 2, REGION_XOR = 3, REGION_DIFF = 4, REGION_COPY = 5 };

struct win16_span {
    int32_t y, left, right;
};

struct win16_spans {
    unsigned refs, count, capacity;
    struct win16_span entries[];
};

static void release_spans(struct win16_spans *spans)
{
    if (spans && !--spans->refs) free(spans);
}

static void retain_spans(struct win16_spans *spans)
{
    if (spans) ++spans->refs;
}

static uint16_t region_kind(const win16_region *region)
{
    if (region->spans) return COMPLEX_REGION;
    return region->bounds[0] < region->bounds[2] && region->bounds[1] < region->bounds[3] ?
        SIMPLE_REGION : NULL_REGION;
}

static uint16_t copy_region(win16_region *target, const win16_region *source)
{
    retain_spans(source->spans);
    release_spans(target->spans);
    *target = *source;
    return region_kind(target);
}

static int clip_contains(const win16_dc *dc, int32_t x, int32_t y)
{
    if (!dc->clip.active) return 1;
    const int32_t *box = dc->clip.bounds;
    if (x < box[0] || x >= box[2] || y < box[1] || y >= box[3]) return 0;
    const struct win16_spans *spans = dc->clip.spans;
    if (!spans) return 1;
    unsigned lo = 0, hi = spans->count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2u;
        const struct win16_span *span = &spans->entries[mid];
        if (span->y < y || (span->y == y && span->right <= x)) lo = mid + 1u;
        else if (span->y > y || span->left > x) hi = mid;
        else return 1;
    }
    return 0;
}

static int add_span(win16_region *region, int32_t y, int32_t left, int32_t right)
{
    if (left >= right) return 1;
    struct win16_spans *spans = region->spans;
    if (!spans || spans->count == spans->capacity) {
        int first = !spans;
        unsigned capacity = spans ? spans->capacity * 2u : 16u;
        if (capacity > 1048576u) return 0;
        spans = realloc(spans, sizeof(*spans) + capacity * sizeof(*spans->entries));
        if (!spans) return 0;
        if (first) {
            spans->refs = 1u;
            spans->count = 0u;
            region->bounds[0] = left;
            region->bounds[1] = y;
            region->bounds[2] = right;
        }
        region->spans = spans;
        spans->capacity = capacity;
    }
    region->bounds[0] = minimum(left, region->bounds[0]);
    region->bounds[2] = maximum(right, region->bounds[2]);
    region->bounds[3] = y + 1;
    spans->entries[spans->count++] = (struct win16_span){y, left, right};
    return 1;
}

static void simplify_region(win16_region *region)
{
    const int32_t *box = region->bounds;
    struct win16_spans *spans = region->spans;
    if (!spans || spans->count != (unsigned)(box[3] - box[1])) return;
    for (unsigned i = 0; i < spans->count; ++i)
        if (spans->entries[i].left != box[0] || spans->entries[i].right != box[2]) return;
    release_spans(spans);
    region->spans = NULL;
}

static win16_region rect_region(int32_t left, int32_t top, int32_t right, int32_t bottom)
{
    return (win16_region){{minimum(left, right), minimum(top, bottom), maximum(left, right), maximum(top, bottom)}, 1u, NULL};
}

static uint16_t create_region(xxemul_win16 *process, const uint8_t *args, int ellipse)
{
    unsigned index = 0;
    while (index < WIN16_REGION_COUNT && process->regions[index].active) ++index;
    if (index == WIN16_REGION_COUNT) return 0u;
    win16_region region = rect_region((int16_t)win16_u16(args + 6u), (int16_t)win16_u16(args + 4u),
                                      (int16_t)win16_u16(args + 2u), (int16_t)win16_u16(args));
    if (ellipse && region_kind(&region) != NULL_REGION) {
        const int32_t *box = region.bounds;
        double cx = (box[0] + box[2]) * 0.5, cy = (box[1] + box[3]) * 0.5;
        win16_region result = {.active = 1};
        for (int32_t y = box[1]; y < box[3]; ++y) {
            double dy = (y + 0.5 - cy) / (cy - box[1]);
            double dx = (cx - box[0]) * sqrt(1.0 - dy * dy);
            if (!add_span(&result, y, (int32_t)ceil(cx - dx - 0.5), (int32_t)floor(cx + dx - 0.5) + 1)) {
                release_spans(result.spans);
                return 0u;
            }
        }
        simplify_region(&result);
        region = result;
    }
    process->regions[index] = region;
    return (uint16_t)(WIN16_REGION_FIRST + index);
}

static win16_region *get_region(xxemul_win16 *process, uint16_t handle)
{
    const unsigned index = handle - WIN16_REGION_FIRST;
    return index < WIN16_REGION_COUNT && process->regions[index].active ? &process->regions[index] : NULL;
}

uint16_t win16_delete_region(xxemul_win16 *process, uint16_t handle)
{
    win16_region *region = get_region(process, handle);
    if (!region) return 0u;
    release_spans(region->spans);
    *region = (win16_region){0};
    return 1u;
}

static uint16_t select_clip_region(xxemul_win16 *process, win16_dc *dc, uint16_t handle)
{
    if (!handle) {
        release_spans(dc->clip.spans);
        dc->clip = (win16_region){0};
        return SIMPLE_REGION;
    }
    win16_region *region = get_region(process, handle);
    return region ? copy_region(&dc->clip, region) : 0u;
}

static int32_t next_edge(const win16_region *region, int32_t y, unsigned edge)
{
    if (!region->spans) {
        if (y < region->bounds[1] || y >= region->bounds[3] || edge >= 2u) return INT32_MAX;
        return region->bounds[edge * 2u];
    }
    if (edge / 2u >= region->spans->count) return INT32_MAX;
    const struct win16_span *span = &region->spans->entries[edge / 2u];
    if (span->y != y) return INT32_MAX;
    return edge & 1u ? span->right : span->left;
}

/* Sweep both rows from left to right. At coincident edges both memberships
 * change before the boolean operation, so touching spans stay merged. */
static uint16_t combine_regions(win16_region *dest, const win16_region *a, const win16_region *b, uint16_t mode)
{
    if (!dest || !a || mode < REGION_AND || mode > REGION_COPY) return 0u;
    if (mode == REGION_COPY) return copy_region(dest, a);
    if (!b) return 0u;
    if (mode == REGION_AND && !a->spans && !b->spans) {
        win16_region box = {{maximum(a->bounds[0], b->bounds[0]), maximum(a->bounds[1], b->bounds[1]),
                             minimum(a->bounds[2], b->bounds[2]), minimum(a->bounds[3], b->bounds[3])}, 1u, NULL};
        if (region_kind(&box) == NULL_REGION) box = (win16_region){.active = 1};
        return copy_region(dest, &box);
    }
    win16_region result = {.active = 1};
    unsigned ia = 0, ib = 0;
    int32_t top = minimum(a->bounds[1], b->bounds[1]), bottom = maximum(a->bounds[3], b->bounds[3]);
    for (int32_t y = top; y < bottom; ++y) {
        int32_t start = 0;
        int inside = 0;
        if (!a->spans) ia = 0;
        if (!b->spans) ib = 0;
        for (;;) {
            int32_t xa = next_edge(a, y, ia), xb = next_edge(b, y, ib);
            int32_t x = minimum(xa, xb);
            if (x == INT32_MAX) break;
            if (x == xa) ++ia;
            if (x == xb) ++ib;
            int first = ia & 1u, second = ib & 1u;
            int selected = mode == REGION_AND ? first && second : mode == REGION_OR ? first || second :
                           mode == REGION_XOR ? first != second : first && !second;
            if (selected && !inside) start = x;
            if (!selected && inside && !add_span(&result, y, start, x)) {
                release_spans(result.spans);
                return 0u;
            }
            inside = selected;
        }
    }
    simplify_region(&result);
    release_spans(dest->spans);
    *dest = result;
    return region_kind(dest);
}
