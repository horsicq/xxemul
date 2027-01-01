/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

typedef enum linq_operation {
    LINQ_WHERE = 1, LINQ_SELECT, LINQ_SKIP, LINQ_TAKE, LINQ_CONCAT, LINQ_EMPTY,
    LINQ_RANGE, LINQ_REPEAT, LINQ_DEFAULT, LINQ_REVERSE, LINQ_ORDER, LINQ_ORDER_DESCENDING,
    LINQ_THEN, LINQ_THEN_DESCENDING, LINQ_TAKE_WHILE, LINQ_ZIP, LINQ_SELECT_MANY,
    LINQ_DISTINCT, LINQ_UNION, LINQ_EXCEPT, LINQ_INTERSECT, LINQ_GROUP_BY, LINQ_JOIN, LINQ_GROUP_JOIN,
    LINQ_GROUP, LINQ_LOOKUP
} linq_operation;

typedef struct linq_plan {
    linq_operation operation;
    const xxemul_dotnet_type *element, *input_element, *second_element, *key_type;
    const xxemul_dotnet_type *collection_type;
    bcl_collection *lookup;
    uint32_t source, second, function, secondary, projection, comparer;
    int32_t number, limit;
    unsigned indexed;
    xxemul_dotnet_value item;
} linq_plan;

typedef struct linq_row {
    xxemul_dotnet_value item, key;
    size_t index;
} linq_row;

typedef struct linq_cursor {
    struct linq_cursor *input, *inner;
    const bcl_object *record;
    const xxemul_dotnet_type *element;
    bcl_collection *seen;
    linq_row *rows;
    xxemul_dotnet_value outer;
    size_t length, capacity, position, match;
    uint32_t source, version, enumerator, slot, groups, matches;
    unsigned initialized, source_ready, done, second, depth, view;
} linq_cursor;

struct bcl_linq {
    bcl_kind kind;
    union {
        linq_plan plan;
        linq_cursor cursor;
        xxemul_dotnet_value tuple[8];
    } state;
};

/* Host recursion of nested sequences and enumerators, counted host-wide:
 * a guest sequence can hand out a native enumerator at every level. */
enum { LINQ_NESTING = 32768 };

static const char linq_enumerable[] = "System.Collections.Generic.IEnumerable`1";
static const char linq_ordered[] = "System.Linq.IOrderedEnumerable`1";
static const char linq_enumerator[] = "System.Collections.Generic.IEnumerator`1";
static const char linq_grouping[] = "System.Linq.IGrouping`2";
static const char linq_lookup[] = "System.Linq.ILookup`2";

/* VM method callbacks pass the leading info member of a loaded or closed
 * method. Its parsed types are available even if a type was never interned. */
static const xxemul_dotnet_signature *linq_signature(const xxemul_dotnet_method_info *method)
{
    return &((const xxemul_dotnet_method *)method)->signature;
}

static void linq_cursor_clear(xxemul_dotnet_bcl_host *h, linq_cursor *c)
{
    if (c->input) {
        linq_cursor_clear(h, c->input);
        host_free(h, c->input, sizeof(*c->input));
    }
    if (c->inner) {
        linq_cursor_clear(h, c->inner);
        host_free(h, c->inner, sizeof(*c->inner));
    }
    if (c->seen) bcl_collection_free(h, c->seen);
    host_free(h, c->rows, c->capacity * sizeof(*c->rows));
    memset(c, 0, sizeof(*c));
}

static void bcl_linq_free(xxemul_dotnet_bcl_host *h, bcl_linq *record)
{
    if (record->kind == BCL_LINQ_ENUMERATOR) linq_cursor_clear(h, &record->state.cursor);
    if (record->kind == BCL_LINQ_SEQUENCE && record->state.plan.lookup)
        bcl_collection_free(h, record->state.plan.lookup);
    host_free(h, record, sizeof(*record));
}

static void linq_cursor_visit(const linq_cursor *c, void (*visit)(void *, uint32_t), void *visitor)
{
    size_t i;
    for (; c; c = c->input) {
        visit(visitor, c->source);
        visit(visitor, c->enumerator);
        visit(visitor, c->groups);
        visit(visitor, c->matches);
        visit(visitor, xxemul_dotnet_vm_value_reference(c->outer));
        if (c->seen) bcl_collection_visit(c->seen, visit, visitor);
        if (c->inner) linq_cursor_visit(c->inner, visit, visitor);
        for (i = 0; i < c->length; ++i) {
            visit(visitor, xxemul_dotnet_vm_value_reference(c->rows[i].item));
            visit(visitor, xxemul_dotnet_vm_value_reference(c->rows[i].key));
        }
    }
}

static void bcl_linq_visit(const bcl_linq *record, void (*visit)(void *, uint32_t), void *visitor)
{
    if (record->kind == BCL_LINQ_SEQUENCE) {
        const linq_plan *p = &record->state.plan;
        visit(visitor, p->source);
        visit(visitor, p->second);
        visit(visitor, p->function);
        visit(visitor, p->secondary);
        visit(visitor, p->projection);
        visit(visitor, p->comparer);
        if (p->lookup) bcl_collection_visit(p->lookup, visit, visitor);
        visit(visitor, xxemul_dotnet_vm_value_reference(p->item));
    } else if (record->kind == BCL_LINQ_ENUMERATOR) linq_cursor_visit(&record->state.cursor, visit, visitor);
    else {
        size_t i;
        for (i = 0; i < 8; ++i) visit(visitor, xxemul_dotnet_vm_value_reference(record->state.tuple[i]));
    }
}

static xxemul_status linq_attach(xxemul_dotnet_bcl_host *h, bcl_object *record)
{
    if (record->linq) return XXEMUL_STATUS_INVALID_IMAGE;
    record->linq = host_alloc(h, sizeof(*record->linq));
    if (!record->linq) return XXEMUL_STATUS_LIMIT_REACHED;
    record->linq->kind = record->kind;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_charge(xxemul_dotnet_bcl_host *h)
{
    if (!h->remaining_instructions) return XXEMUL_STATUS_LIMIT_REACHED;
    --h->remaining_instructions;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_source(xxemul_dotnet_vm *vm, xxemul_dotnet_value arg, uint32_t *source)
{
    if (arg.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *source = (uint32_t)arg.bits;
    return *source ? XXEMUL_STATUS_OK :
        xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "source");
}

static xxemul_status linq_get_plan(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *plan,
                                   const xxemul_dotnet_type *type, xxemul_dotnet_value *result)
{
    bcl_object *record;
    xxemul_status status;
    if (!xxemul_dotnet_vm_closed_type(vm, type->name)) {
        const char *definition = collection_type_is(type->name, linq_ordered) ? linq_ordered : linq_enumerable;
        status = xxemul_dotnet_vm_construct_type(vm, definition, 18, type->arguments, 1, &type);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    status = new_host_object(h, vm, type->name, BCL_LINQ_SEQUENCE, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    status = linq_attach(h, record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->linq->state.plan = *plan;
    *result = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_add_row(xxemul_dotnet_bcl_host *h, linq_cursor *c, xxemul_dotnet_value item)
{
    if (c->length == c->capacity) {
        linq_row *rows;
        size_t capacity = c->capacity ? c->capacity * 2 : 4;
        if (capacity > INT32_MAX || capacity > SIZE_MAX / sizeof(*rows)) return XXEMUL_STATUS_LIMIT_REACHED;
        rows = host_alloc(h, capacity * sizeof(*rows));
        if (!rows) return XXEMUL_STATUS_LIMIT_REACHED;
        if (c->length) memcpy(rows, c->rows, c->length * sizeof(*rows));
        host_free(h, c->rows, c->capacity * sizeof(*rows));
        c->rows = rows;
        c->capacity = capacity;
    }
    c->rows[c->length++].item = item;
    return XXEMUL_STATUS_OK;
}

static int linq_ordering(linq_operation operation)
{
    return operation == LINQ_ORDER || operation == LINQ_ORDER_DESCENDING ||
           operation == LINQ_THEN || operation == LINQ_THEN_DESCENDING;
}

#ifdef _WIN32
static xxemul_status bcl_linguistic_compare(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                         xxemul_dotnet_value left, xxemul_dotnet_value right, int32_t *order)
{
    everyday_text a = {0}, b = {0};
    xxemul_status status;
    if (!left.bits || !right.bits) {
        *order = (left.bits != 0) - (right.bits != 0);
        return XXEMUL_STATUS_OK;
    }
    status = everyday_read_text(h, vm, left, &a);
    if (status == XXEMUL_STATUS_OK) status = everyday_read_text(h, vm, right, &b);
    if (status == XXEMUL_STATUS_OK) {
        if (a.length > INT_MAX || b.length > INT_MAX) status = XXEMUL_STATUS_LIMIT_REACHED;
        else {
            int comparison = CompareStringEx(LOCALE_NAME_USER_DEFAULT, 0,
                a.length ? (const WCHAR *)a.units : L"", a.length ? (int)a.length : -1,
                b.length ? (const WCHAR *)b.units : L"", b.length ? (int)b.length : -1, NULL, NULL, 0);
            if (comparison) *order = comparison - CSTR_EQUAL;
            else status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    host_free(h, b.units, b.bytes);
    host_free(h, a.units, a.bytes);
    return status;
}
#endif

static xxemul_status linq_sort(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                               const linq_plan *const *levels, size_t depth, linq_cursor *c)
{
    linq_row *source = c->rows, *target = NULL, *allocated = NULL;
    xxemul_dotnet_value *keys;
    bcl_root key_root = {0}, row_root = {0};
    size_t width, i, bytes = c->length * sizeof(*target);
    size_t level, key_bytes;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!c->length) return XXEMUL_STATUS_OK;
    if (c->length > SIZE_MAX / sizeof(*keys) / depth) return XXEMUL_STATUS_LIMIT_REACHED;
    key_bytes = c->length * depth * sizeof(*keys);
    keys = host_alloc(h, key_bytes);
    if (!keys) return XXEMUL_STATUS_LIMIT_REACHED;
    key_root.span = keys;
    key_root.count = c->length * depth;
    key_root.stride = sizeof(*keys);
    host_root(h, vm, &key_root);
    host_root(h, vm, &row_root);
    for (level = 0; level < depth; ++level) {
        const linq_plan *p = levels[depth - level - 1];
        for (i = 0; i < c->length; ++i) {
            source[i].index = i;
            status = xxemul_dotnet_vm_invoke_delegate(vm, p->function, &source[i].item, 1, &keys[i * depth + level]);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
    }
    if (c->length < 2) goto done;
    allocated = target = host_alloc(h, bytes);
    if (!target) {
        status = XXEMUL_STATUS_LIMIT_REACHED;
        goto done;
    }
    /* Each merge pass leaves some rows only in the second buffer. */
    row_root.span = &target->item;
    row_root.count = c->length;
    row_root.stride = sizeof(*target);
    for (width = 1; width < c->length; width *= 2) {
        linq_row *swap;
        for (i = 0; i < c->length; i += width * 2) {
            size_t middle = i + width < c->length ? i + width : c->length;
            size_t last = middle + width < c->length ? middle + width : c->length;
            size_t left = i, right = middle, dest;
            for (dest = i; dest < last; ++dest) {
                int32_t order = 0;
                if (right == last) order = -1;
                else if (left == middle) order = 1;
                else for (level = 0; level < depth && !order; ++level) {
                    const linq_plan *p = levels[depth - level - 1];
                    status = linq_charge(h);
                    if (status == XXEMUL_STATUS_OK)
                        status = collection_order_by(h, vm, p->key_type, p->comparer,
                            keys[source[left].index * depth + level], keys[source[right].index * depth + level], &order);
                    if (status != XXEMUL_STATUS_OK) goto done;
                    if (p->operation == LINQ_ORDER_DESCENDING || p->operation == LINQ_THEN_DESCENDING)
                        order = (order < 0) - (order > 0);
                }
                target[dest] = order <= 0 ? source[left++] : source[right++];
            }
        }
        swap = source;
        source = target;
        target = swap;
    }
    if (source != c->rows) memcpy(c->rows, source, bytes);
    status = XXEMUL_STATUS_OK;
done:
    host_unroot(h, &row_root);
    host_unroot(h, &key_root);
    host_free(h, allocated, bytes);
    host_free(h, keys, key_bytes);
    return status;
}

static xxemul_status linq_next(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c,
                               xxemul_dotnet_value *item, int *available);
static xxemul_status linq_enumeration(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *record,
                                      const xxemul_dotnet_method_info *m, xxemul_dotnet_value *result);

/* One step of a nested enumerator, for xxemul_dotnet_vm_with_stack(). */
typedef struct linq_step {
    xxemul_dotnet_bcl_host *h;
    xxemul_dotnet_vm *vm;
    linq_cursor *cursor;
    bcl_object *record;
    const xxemul_dotnet_method_info *method;
    xxemul_dotnet_value *item;
    int *available;
} linq_step;

static xxemul_status linq_step_run(void *context);

static xxemul_status linq_enumerator_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c,
                                          unsigned operation, xxemul_dotnet_value *item)
{
    static const char *const names[] = {[XXEMUL_DOTNET_ENUM_MOVE] = "MoveNext",
        [XXEMUL_DOTNET_ENUM_CURRENT] = "get_Current", [XXEMUL_DOTNET_ENUM_DISPOSE] = "Dispose"};
    bcl_object *record = lookup(h, vm, c->enumerator);
    xxemul_dotnet_value receiver = object_value(c->enumerator);
    xxemul_dotnet_method_info method = {.type_name = linq_enumerator, .signature = "()", .has_this = 1};
    const xxemul_dotnet_type *type;
    method.name = names[operation];
    if (record && record->kind == BCL_LINQ_ENUMERATOR) {
        /* This call nests natively, with no guest frame to stop it. */
        xxemul_status status;
        if (h->linq_depth >= LINQ_NESTING)
            return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "LINQ enumerator nesting limit reached");
        ++h->linq_depth;
        linq_step step = {.h = h, .vm = vm, .record = record, .method = &method, .item = item};
        status = xxemul_dotnet_vm_with_stack(vm, linq_step_run, &step);
        --h->linq_depth;
        return status;
    }
    if (record && record->kind == BCL_ENUMERATOR && record->codec == 1)
        return collection_enumerator_call(h, vm, &method, receiver, record, NULL, item);
    type = xxemul_dotnet_vm_closed_type(vm, xxemul_dotnet_vm_object_type(vm, c->enumerator));
    if (type && type->element_type == 17 && (type->token >> 24) != 2 && collection_type_has(type->name, "+Enumerator"))
        return collection_enumerator_call(h, vm, &method, receiver, NULL, type, item);
    return xxemul_dotnet_vm_enumeration_guest(vm, c->enumerator, c->element, operation, item);
}

/* Only explicit managed enumeration can run guest finally blocks. Heap
 * reclamation releases the native cursor without invoking managed code. */
static xxemul_status linq_finish(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c, xxemul_status status)
{
    if (c->inner) status = linq_finish(h, vm, c->inner, status);
    if (c->input) status = linq_finish(h, vm, c->input, status);
    if (c->enumerator) {
        xxemul_dotnet_value ignored;
        xxemul_status disposed;
        /* Hard interpreter stops do not unwind managed finally blocks. A
         * guest Dispose would reenter the VM and could clear the diagnostic. */
        if (status != XXEMUL_STATUS_OK &&
            (status != XXEMUL_STATUS_ADDRESS_FAULT || !xxemul_dotnet_vm_exception(vm))) return status;
        disposed = linq_enumerator_call(h, vm, c, XXEMUL_DOTNET_ENUM_DISPOSE, &ignored);
        c->enumerator = 0;
        if (disposed != XXEMUL_STATUS_OK) return disposed;
    }
    return status;
}

static xxemul_status linq_input(xxemul_dotnet_bcl_host *h, linq_cursor *c, linq_cursor **input, uint32_t source,
                                const xxemul_dotnet_type *element)
{
    if (*input) return XXEMUL_STATUS_OK;
    if (c->depth >= LINQ_NESTING) return XXEMUL_STATUS_LIMIT_REACHED;
    *input = host_alloc(h, sizeof(**input));
    if (!*input) return XXEMUL_STATUS_LIMIT_REACHED;
    (*input)->source = source;
    (*input)->element = element;
    (*input)->depth = c->depth + 1;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_next_sorted(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                      linq_cursor *c, xxemul_dotnet_value *item, int *available)
{
    xxemul_status status;
    if (!c->initialized) {
        const linq_plan *levels[64], *primary = p;
        size_t depth = 1;
        levels[0] = p;
        while (primary->operation == LINQ_THEN || primary->operation == LINQ_THEN_DESCENDING) {
            const bcl_object *ordered = lookup(h, vm, primary->source);
            if (depth == sizeof(levels) / sizeof(*levels)) return XXEMUL_STATUS_LIMIT_REACHED;
            if (!ordered || ordered->kind != BCL_LINQ_SEQUENCE || !ordered->linq)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            primary = &ordered->linq->state.plan;
            if (!linq_ordering(primary->operation)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            levels[depth++] = primary;
        }
        status = linq_input(h, c, &c->input, primary->source, primary->input_element);
        if (status != XXEMUL_STATUS_OK) return status;
        do {
            status = linq_next(h, vm, c->input, item, available);
            if (status != XXEMUL_STATUS_OK) return status;
            if (*available && (status = linq_add_row(h, c, *item)) != XXEMUL_STATUS_OK) return status;
        } while (*available);
        if (p->operation != LINQ_REVERSE && (status = linq_sort(h, vm, levels, depth, c)) != XXEMUL_STATUS_OK) return status;
        c->initialized = 1;
    }
    if (c->position < c->length) {
        size_t index = p->operation == LINQ_REVERSE ? c->length - 1 - c->position : c->position;
        ++c->position;
        *item = c->rows[index].item;
        *available = 1;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status tuple_new(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                               const xxemul_dotnet_value *items, xxemul_dotnet_value *result);

static xxemul_status linq_next_zip(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p, linq_cursor *c,
                                   xxemul_dotnet_value *item, int *available)
{
    xxemul_dotnet_value args[2] = {{0}};
    bcl_root root = {.values = {&args[1]}};
    xxemul_status status = linq_input(h, c, &c->inner, p->second, p->second_element);
    if (status == XXEMUL_STATUS_OK) status = linq_next(h, vm, c->input, &c->outer, available);
    if (status != XXEMUL_STATUS_OK || !*available) return status;
    host_root(h, vm, &root);
    status = linq_next(h, vm, c->inner, &args[1], available);
    host_unroot(h, &root);
    if (status != XXEMUL_STATUS_OK || !*available) return status;
    args[0] = c->outer;
    if (p->function) return xxemul_dotnet_vm_invoke_delegate(vm, p->function, args, 2, item);
    return tuple_new(h, vm, p->element, args, item);
}

static xxemul_status linq_next_flat(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p, linq_cursor *c,
                                    xxemul_dotnet_value *item, int *available)
{
    xxemul_status status;
    for (;;) {
        if (c->inner && c->inner->source) {
            status = linq_next(h, vm, c->inner, item, available);
            if (status != XXEMUL_STATUS_OK) return status;
            if (*available) {
                if (p->projection) {
                    xxemul_dotnet_value args[] = {c->outer, *item};
                    return xxemul_dotnet_vm_invoke_delegate(vm, p->projection, args, 2, item);
                }
                return XXEMUL_STATUS_OK;
            }
            linq_cursor_clear(h, c->inner);
        }
        status = linq_next(h, vm, c->input, &c->outer, available);
        if (status != XXEMUL_STATUS_OK || !*available) return status;
        {
            xxemul_dotnet_value args[] = {c->outer, value(XXEMUL_DOTNET_VALUE_I4, c->position)}, sequence;
            uint32_t source;
            if (p->indexed && c->position > INT32_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            ++c->position;
            status = xxemul_dotnet_vm_invoke_delegate(vm, p->function, args, p->indexed ? 2 : 1, &sequence);
            if (status != XXEMUL_STATUS_OK) return status;
            if (sequence.kind == XXEMUL_DOTNET_VALUE_OBJECT && !sequence.bits)
                return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
            status = linq_source(vm, sequence, &source);
            if (status != XXEMUL_STATUS_OK) return status;
            status = linq_input(h, c, &c->inner, source, p->second_element);
            if (status != XXEMUL_STATUS_OK) return status;
            c->inner->source = source;
            c->inner->element = p->second_element;
            c->inner->depth = c->depth + 1;
        }
    }
}

static xxemul_status linq_make_index(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_type *type,
                                     uint32_t comparer, bcl_collection **index)
{
    *index = host_alloc(h, sizeof(**index));
    if (!*index) return XXEMUL_STATUS_LIMIT_REACHED;
    (*index)->kind = COLLECTION_SET;
    (*index)->type = type;
    (*index)->comparer = comparer;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_mark_seen(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *set,
                                    xxemul_dotnet_value item, int *added)
{
    uint32_t hash, *link;
    xxemul_status status = collection_find(h, vm, set, item, &hash, &link);
    if (status != XXEMUL_STATUS_OK) return status;
    *added = !link || !*link;
    return *added ? collection_insert(h, set, hash, item, (xxemul_dotnet_value){0}) : XXEMUL_STATUS_OK;
}

static xxemul_status linq_set_start(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p, linq_cursor *c)
{
    xxemul_status status = linq_make_index(h, p->collection_type, p->comparer, &c->seen);
    if (status != XXEMUL_STATUS_OK || (p->operation != LINQ_EXCEPT && p->operation != LINQ_INTERSECT)) return status;
    status = linq_input(h, c, &c->inner, p->second, p->second_element);
    if (status != XXEMUL_STATUS_OK) return status;
    {
        xxemul_dotnet_value item = {0};
        bcl_root root = {.values = {&item}};
        int available = 1, added;
        host_root(h, vm, &root);
        while (status == XXEMUL_STATUS_OK && available) {
            status = linq_next(h, vm, c->inner, &item, &available);
            if (status == XXEMUL_STATUS_OK && available) status = linq_mark_seen(h, vm, c->seen, item, &added);
        }
        host_unroot(h, &root);
        return status;
    }
}

static xxemul_status linq_next_grouped(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                       linq_cursor *c, xxemul_dotnet_value *item, int *available);

static xxemul_status linq_next_plan(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p, linq_cursor *c,
                                    xxemul_dotnet_value *item, int *available)
{
    xxemul_status status;
    if (p->operation == LINQ_EMPTY) return XXEMUL_STATUS_OK;
    if (p->operation == LINQ_RANGE || p->operation == LINQ_REPEAT) {
        if (c->position < (size_t)p->limit) {
            *item = p->operation == LINQ_RANGE ? value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)((int64_t)p->number + (int64_t)c->position)) : p->item;
            ++c->position;
            *available = 1;
        }
        return XXEMUL_STATUS_OK;
    }
    if (p->operation == LINQ_TAKE && c->position >= (size_t)p->limit) return XXEMUL_STATUS_OK;
    if (p->operation == LINQ_REVERSE || linq_ordering(p->operation))
        return linq_next_sorted(h, vm, p, c, item, available);
    status = linq_input(h, c, &c->input, c->second ? p->second : p->source,
                        c->second ? p->second_element : p->input_element);
    if (status != XXEMUL_STATUS_OK) return status;
    if (p->operation == LINQ_ZIP) return linq_next_zip(h, vm, p, c, item, available);
    if (p->operation == LINQ_SELECT_MANY) return linq_next_flat(h, vm, p, c, item, available);
    if (p->operation >= LINQ_GROUP_BY) return linq_next_grouped(h, vm, p, c, item, available);
    if (p->operation >= LINQ_DISTINCT && !c->seen) {
        status = linq_set_start(h, vm, p, c);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    for (;;) {
        xxemul_dotnet_value args[2], projected;
        status = linq_next(h, vm, c->input, item, available);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!*available) {
            if ((p->operation == LINQ_CONCAT || p->operation == LINQ_UNION) && !c->second) {
                linq_cursor_clear(h, c->input);
                c->input->source = p->second;
                c->input->element = p->second_element;
                c->input->depth = c->depth + 1;
                c->second = 1;
                continue;
            }
            if (p->operation == LINQ_DEFAULT && !c->position) {
                *item = p->item;
                *available = 1;
                ++c->position;
            }
            return XXEMUL_STATUS_OK;
        }
        if (p->operation == LINQ_SKIP && c->position < (size_t)p->limit) {
            ++c->position;
            continue;
        }
        if (p->operation == LINQ_WHERE || p->operation == LINQ_SELECT || p->operation == LINQ_TAKE_WHILE) {
            args[0] = *item;
            args[1] = value(XXEMUL_DOTNET_VALUE_I4, c->position);
            if (p->indexed && c->position > INT32_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            ++c->position;
            status = xxemul_dotnet_vm_invoke_delegate(vm, p->function, args, p->indexed ? 2 : 1, &projected);
            if (status != XXEMUL_STATUS_OK) return status;
            if (p->operation == LINQ_SELECT) *item = projected;
            else if (!projected.bits) {
                if (p->operation == LINQ_WHERE) continue;
                *available = 0;
                return XXEMUL_STATUS_OK;
            }
        }
        if (p->operation == LINQ_TAKE) ++c->position;
        if (p->operation == LINQ_DEFAULT) c->position = 1;
        if (p->operation == LINQ_INTERSECT) {
            uint32_t hash, *link;
            status = collection_find(h, vm, c->seen, *item, &hash, &link);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!link || !*link) continue;
            collection_remove(c->seen, link);
        } else if (c->seen) {
            int added;
            status = linq_mark_seen(h, vm, c->seen, *item, &added);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!added) continue;
        }
        return XXEMUL_STATUS_OK;
    }
}

static xxemul_status linq_next_guest(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c,
                                     xxemul_dotnet_value *item, int *available)
{
    xxemul_dotnet_value result;
    xxemul_status status;
    if (!c->enumerator) {
        status = xxemul_dotnet_vm_enumeration_guest(vm, c->source, c->element, XXEMUL_DOTNET_ENUM_GET, &result);
        if (status != XXEMUL_STATUS_OK) return status;
        if (result.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_INVALID_IMAGE;
        if (!result.bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        c->enumerator = (uint32_t)result.bits;
    }
    status = linq_enumerator_call(h, vm, c, XXEMUL_DOTNET_ENUM_MOVE, &result);
    if (status != XXEMUL_STATUS_OK || !result.bits) return status;
    status = linq_enumerator_call(h, vm, c, XXEMUL_DOTNET_ENUM_CURRENT, item);
    if (status == XXEMUL_STATUS_OK) *available = 1;
    return status;
}

static xxemul_status linq_next_checked(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c,
                                       xxemul_dotnet_value *item, int *available);

static xxemul_status linq_next(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c,
                               xxemul_dotnet_value *item, int *available)
{
    xxemul_status status;
    *available = 0;
    if (c->done) return XXEMUL_STATUS_OK;
    status = linq_charge(h);
    if (status != XXEMUL_STATUS_OK) return status;
    if (h->linq_depth >= LINQ_NESTING)
        return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "LINQ enumerator nesting limit reached");
    ++h->linq_depth;
    linq_step step = {.h = h, .vm = vm, .cursor = c, .item = item, .available = available};
    status = xxemul_dotnet_vm_with_stack(vm, linq_step_run, &step);
    --h->linq_depth;
    return status;
}

static xxemul_status linq_step_run(void *context)
{
    const linq_step *step = (const linq_step *)context;
    return step->cursor ? linq_next_checked(step->h, step->vm, step->cursor, step->item, step->available) :
                          linq_enumeration(step->h, step->vm, step->record, step->method, step->item);
}

static xxemul_status linq_next_checked(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *c,
                                       xxemul_dotnet_value *item, int *available)
{
    const bcl_object *record;
    xxemul_status status;
    if (!c->source_ready) {
        c->record = lookup(h, vm, c->source);
        if (c->record && c->record->kind == BCL_COLLECTION_VIEW) {
            uint32_t parent = c->record->source;
            c->view = c->record->channel;
            c->record = lookup(h, vm, parent);
            if (!c->record && c->view == COLLECTION_READONLY) c->source = parent;
        }
        c->source_ready = 1;
    }
    record = c->record;
    if (record && record->kind == BCL_LINQ_SEQUENCE && record->linq) {
        status = linq_next_plan(h, vm, &record->linq->state.plan, c, item, available);
    } else if (record && record->kind == BCL_COLLECTION && record->collection) {
        bcl_collection *collection = record->collection;
        status = collection_range_update(h, vm, collection);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!c->initialized) {
            c->version = collection->version;
            status = collection_element_type(vm, collection, c->view, &c->element);
            if (status != XXEMUL_STATUS_OK) return status;
            c->initialized = 1;
        }
        if (c->version != collection->version)
            return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        status = collection_next(h, vm, collection, c->view, c->element, &c->slot, item);
        *available = status == XXEMUL_STATUS_OK && c->slot != UINT32_MAX;
    } else {
        size_t length;
        status = xxemul_dotnet_vm_array_length(vm, c->source, &length);
        if (status != XXEMUL_STATUS_OK) {
            const char *text = c->element && c->element->element_type == 3 ? get_string(vm, object_value(c->source), &length) : NULL;
            if (text) {
                if (c->position < xxemul_dotnet_vm_string_units(vm, c->source, NULL)) {
                    xxemul_dotnet_value args[] = {object_value(c->source), value(XXEMUL_DOTNET_VALUE_I4, c->position++)};
                    status = string_slice(h, vm, args, 2, 1, text, length, item);
                    *available = status == XXEMUL_STATUS_OK;
                } else status = XXEMUL_STATUS_OK;
            } else status = linq_next_guest(h, vm, c, item, available);
        }
        else if (c->position < length) {
            status = xxemul_dotnet_vm_array_get(vm, c->source, c->position++, item);
            *available = status == XXEMUL_STATUS_OK;
        }
    }
    if (status != XXEMUL_STATUS_OK || !*available) {
        c->done = 1;
        status = linq_finish(h, vm, c, status);
    }
    return status;
}

static xxemul_status linq_each(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source,
                               const xxemul_dotnet_type *element, xxemul_status (*consume)(void *, xxemul_dotnet_value, int *),
                               void *context)
{
    linq_cursor cursor = {.source = source, .element = element};
    xxemul_dotnet_value item = {0};
    bcl_root root = {.values = {&item}, .cursor = &cursor};
    xxemul_status status;
    int available;
    host_root(h, vm, &root);
    while ((status = linq_next(h, vm, &cursor, &item, &available)) == XXEMUL_STATUS_OK && available) {
        int stop = 0;
        status = consume(context, item, &stop);
        if (status != XXEMUL_STATUS_OK || stop) break;
    }
    status = linq_finish(h, vm, &cursor, status);
    host_unroot(h, &root);
    linq_cursor_clear(h, &cursor);
    return status;
}

static xxemul_status linq_new_enumerator(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source,
                                         const xxemul_dotnet_type *element, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_type *type;
    bcl_object *enumerator;
    xxemul_status status = xxemul_dotnet_vm_construct_type(vm, linq_enumerator, 18, element, 1, &type);
    if (status != XXEMUL_STATUS_OK) return status;
    status = new_host_object(h, vm, type->name, BCL_LINQ_ENUMERATOR, &enumerator);
    if (status != XXEMUL_STATUS_OK) return status;
    status = linq_attach(h, enumerator);
    if (status != XXEMUL_STATUS_OK) return status;
    enumerator->linq->state.cursor.source = source;
    enumerator->linq->state.cursor.element = element;
    enumerator->target = xxemul_dotnet_vm_default_value(vm, type->arguments);
    *result = object_value(enumerator->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_enumeration(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *record,
                                      const xxemul_dotnet_method_info *m, xxemul_dotnet_value *result)
{
    xxemul_status status;
    if (!record->linq) return XXEMUL_STATUS_INVALID_IMAGE;
    if (record->kind == BCL_LINQ_SEQUENCE) {
        if (strcmp(m->name, "GetEnumerator")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return linq_new_enumerator(h, vm, record->reference, record->linq->state.plan.element, result);
    }
    if (record->closed == 2) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    if (!strcmp(m->name, "Reset")) return xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
    if (!strcmp(m->name, "Dispose") || !strcmp(m->name, "MoveNext") || !strcmp(m->name, "get_Current")) {
        const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, xxemul_dotnet_vm_object_type(vm, record->reference));
        linq_cursor *cursor = &record->linq->state.cursor;
        status = XXEMUL_STATUS_OK;
        if (!type) return XXEMUL_STATUS_INVALID_IMAGE;
        if (!strcmp(m->name, "get_Current")) return collection_current(vm, type->arguments, m->signature, record->target, result);
        if (!strcmp(m->name, "MoveNext")) {
            int available = 0;
            if (!record->closed) {
                record->closed = 2;
                status = linq_next(h, vm, cursor, &record->target, &available);
                record->closed = 0;
            }
            *result = value(XXEMUL_DOTNET_VALUE_I4, available);
            if (status == XXEMUL_STATUS_OK && available) return XXEMUL_STATUS_OK;
        }
        record->closed = 2;
        status = linq_finish(h, vm, cursor, status);
        linq_cursor_clear(h, cursor);
        record->target = xxemul_dotnet_vm_default_value(vm, type->arguments);
        record->closed = 1;
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status linq_delegate(xxemul_dotnet_vm *vm, xxemul_dotnet_value arg, uint32_t *function)
{
    if (arg.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *function = (uint32_t)arg.bits;
    return *function ? XXEMUL_STATUS_OK : xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
}

static int linq_func(const xxemul_dotnet_type *type, uint16_t arity)
{
    static const char *const definitions[] = {NULL, NULL, "System.Func`2", "System.Func`3"};
    return arity >= 2 && arity <= 3 && type->argument_count == arity && collection_type_is(type->name, definitions[arity]);
}

static int linq_sequence_type(const xxemul_dotnet_type *type)
{
    return type->argument_count == 1 && collection_type_is(type->name, linq_enumerable);
}

static xxemul_status linq_comparer(const xxemul_dotnet_type *type, const char *definition, xxemul_dotnet_value arg,
                                   uint32_t *result)
{
    if (type->argument_count != 1 || !collection_type_is(type->name, definition) || arg.kind != XXEMUL_DOTNET_VALUE_OBJECT)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *result = (uint32_t)arg.bits;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_group_arguments(xxemul_dotnet_vm *vm, linq_plan *p, const xxemul_dotnet_signature *signature,
                                          const xxemul_dotnet_value *a, size_t count);

static xxemul_status linq_query(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_operation operation,
                                const xxemul_dotnet_signature *signature, const xxemul_dotnet_value *a, size_t count,
                                xxemul_dotnet_value *result)
{
    const xxemul_dotnet_type *type = &signature->return_type;
    const xxemul_dotnet_type *parameters = signature->parameters;
    linq_plan p = {.operation = operation, .element = type->arguments};
    int64_t number, limit;
    xxemul_status status;
    if (operation == LINQ_EMPTY) {
        /* .NET Framework returns one empty array for each type. */
        xxemul_dotnet_method_info info = {0};
        size_t length = strlen(p.element->name) + 5;
        char *text;
        if (count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        text = host_alloc(h, length);
        if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
        snprintf(text, length, "()%s[]", p.element->name);
        info.signature = text;
        status = everyday_array_empty(h, vm, &info, result);
        host_free(h, text, length);
        return status;
    } else if (operation == LINQ_RANGE || operation == LINQ_REPEAT) {
        if (count != 2 || !integer(a[1], &limit) || limit > INT32_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (limit < 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        p.limit = (int32_t)limit;
        if (operation == LINQ_REPEAT) p.item = a[0];
        else {
            if (!integer(a[0], &number) || number < INT32_MIN || number > INT32_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (number + limit - 1 > INT32_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            p.number = (int32_t)number;
        }
    } else {
        if (!count || (!linq_sequence_type(parameters) &&
            (parameters[0].argument_count != 1 || !collection_type_is(parameters[0].name, linq_ordered))))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        p.input_element = parameters[0].arguments;
        status = linq_source(vm, a[0], &p.source);
        if (status != XXEMUL_STATUS_OK) return status;
        switch (operation) {
            case LINQ_WHERE: case LINQ_SELECT: case LINQ_TAKE_WHILE: case LINQ_SELECT_MANY: {
                const xxemul_dotnet_type *func = parameters + 1;
                if (count != 2 && (operation != LINQ_SELECT_MANY || count != 3)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                if (linq_func(func, 3) && func->arguments[1].element_type == 8) p.indexed = 1;
                else if (!linq_func(func, 2))
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = linq_delegate(vm, a[1], &p.function);
                if (status != XXEMUL_STATUS_OK) return status;
                if (operation == LINQ_SELECT_MANY) {
                    const xxemul_dotnet_type *returned = func->arguments + 1 + p.indexed;
                    if (!linq_sequence_type(returned)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    p.second_element = returned->arguments;
                    if (count == 3) {
                        if (!linq_func(parameters + 2, 3)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                        status = linq_delegate(vm, a[2], &p.projection);
                        if (status != XXEMUL_STATUS_OK) return status;
                    }
                }
                break;
            }
            case LINQ_ORDER: case LINQ_ORDER_DESCENDING: case LINQ_THEN: case LINQ_THEN_DESCENDING:
                if ((count != 2 && count != 3) || !linq_func(parameters + 1, 2)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                p.key_type = parameters[1].arguments + 1;
                status = linq_delegate(vm, a[1], &p.function);
                if (status != XXEMUL_STATUS_OK) return status;
                if (count == 3) {
                    status = linq_comparer(parameters + 2, "System.Collections.Generic.IComparer`1", a[2], &p.comparer);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                break;
            case LINQ_SKIP: case LINQ_TAKE:
                if (count != 2 || !integer(a[1], &limit) || limit > INT32_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                p.limit = limit < 0 ? 0 : (int32_t)limit;
                break;
            case LINQ_CONCAT: case LINQ_DISTINCT: case LINQ_UNION: case LINQ_EXCEPT: case LINQ_INTERSECT: case LINQ_ZIP: {
                size_t expected = operation == LINQ_DISTINCT ? 1u : 2u;
                if (count < expected || count > expected + 1 || (operation == LINQ_CONCAT && count != 2))
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                p.collection_type = parameters;
                if (expected == 2) {
                    if (!linq_sequence_type(parameters + 1)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    p.second_element = parameters[1].arguments;
                    status = linq_source(vm, a[1], &p.second);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                if (operation == LINQ_ZIP) {
                    if (count == 3) {
                        if (!linq_func(parameters + 2, 3)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                        status = linq_delegate(vm, a[2], &p.function);
                        if (status != XXEMUL_STATUS_OK) return status;
                    } else if (p.element->argument_count != 2 || !collection_type_is(p.element->name, "System.ValueTuple`2"))
                        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                } else if (count > expected) {
                    status = linq_comparer(parameters + expected, "System.Collections.Generic.IEqualityComparer`1",
                                           a[expected], &p.comparer);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                break;
            }
            case LINQ_GROUP_BY: case LINQ_JOIN: case LINQ_GROUP_JOIN:
                status = linq_group_arguments(vm, &p, signature, a, count);
                if (status != XXEMUL_STATUS_OK) return status;
                break;
            case LINQ_DEFAULT:
                if (count != 1 && count != 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                p.item = count == 2 ? a[1] : xxemul_dotnet_vm_default_value(vm, p.element);
                break;
            case LINQ_REVERSE:
                if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    return linq_get_plan(h, vm, &p, type, result);
}

static xxemul_status linq_group_arguments(xxemul_dotnet_vm *vm, linq_plan *p, const xxemul_dotnet_signature *signature,
                                          const xxemul_dotnet_value *a, size_t count)
{
    const xxemul_dotnet_type *parameters = signature->parameters;
    const xxemul_dotnet_type *element = p->input_element;
    xxemul_dotnet_type arguments[2];
    xxemul_status status;
    size_t index = 2;
    if (p->operation == LINQ_JOIN || p->operation == LINQ_GROUP_JOIN) {
        if ((count != 5 && count != 6) || !linq_sequence_type(parameters + 1) ||
            !linq_func(parameters + 2, 2) || !linq_func(parameters + 3, 2) || !linq_func(parameters + 4, 3))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        p->key_type = parameters[2].arguments + 1;
        p->second_element = element = parameters[1].arguments;
        status = linq_source(vm, a[1], &p->second);
        if (status == XXEMUL_STATUS_OK) status = linq_delegate(vm, a[2], &p->function);
        if (status == XXEMUL_STATUS_OK) status = linq_delegate(vm, a[3], &p->secondary);
        if (status == XXEMUL_STATUS_OK) status = linq_delegate(vm, a[4], &p->projection);
        if (status != XXEMUL_STATUS_OK) return status;
        index = 5;
    } else {
        if (count < 2 || count > 5 || !linq_func(parameters + 1, 2)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        p->key_type = parameters[1].arguments + 1;
        status = linq_delegate(vm, a[1], &p->function);
        if (status != XXEMUL_STATUS_OK) return status;
        if (index < count && linq_func(parameters + index, 2)) {
            element = parameters[index].arguments + 1;
            status = linq_delegate(vm, a[index++], &p->secondary);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (index < count && p->operation == LINQ_GROUP_BY && linq_func(parameters + index, 3) &&
            linq_sequence_type(parameters[index].arguments + 1)) {
            status = linq_delegate(vm, a[index++], &p->projection);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    if (index < count) {
        if (index + 1 != count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = linq_comparer(parameters + index, "System.Collections.Generic.IEqualityComparer`1", a[index], &p->comparer);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    arguments[0] = *p->key_type;
    arguments[1] = *element;
    return xxemul_dotnet_vm_construct_type(vm, linq_grouping, 18, arguments, 2, &p->collection_type);
}

static xxemul_status linq_array_from_rows(xxemul_dotnet_vm *vm, const linq_cursor *buffer,
                                         const xxemul_dotnet_type *element, uint32_t *array)
{
    xxemul_status status = xxemul_dotnet_vm_new_array(vm, element->name, buffer->length, array);
    size_t i;
    for (i = 0; status == XXEMUL_STATUS_OK && i < buffer->length; ++i)
        status = xxemul_dotnet_vm_array_set(vm, *array, i, buffer->rows[i].item);
    return status;
}

typedef struct linq_groups {
    linq_cursor *buffers;
    size_t count, capacity;
    bcl_collection *index;
} linq_groups;

static xxemul_status linq_add_group_item(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_groups *groups,
                                         xxemul_dotnet_value key, xxemul_dotnet_value item)
{
    uint32_t hash, *link;
    xxemul_status status = collection_find(h, vm, groups->index, key, &hash, &link);
    size_t group;
    if (status != XXEMUL_STATUS_OK) return status;
    if (link && *link) group = (size_t)groups->index->entries[*link - 1].value.bits;
    else {
        if (groups->count == groups->capacity) {
            size_t capacity = groups->capacity ? groups->capacity * 2 : 4;
            linq_cursor *buffers;
            if (capacity > INT32_MAX || capacity > SIZE_MAX / sizeof(*buffers)) return XXEMUL_STATUS_LIMIT_REACHED;
            buffers = host_alloc(h, capacity * sizeof(*buffers));
            if (!buffers) return XXEMUL_STATUS_LIMIT_REACHED;
            if (groups->count) memcpy(buffers, groups->buffers, groups->count * sizeof(*buffers));
            host_free(h, groups->buffers, groups->capacity * sizeof(*buffers));
            groups->buffers = buffers;
            groups->capacity = capacity;
        }
        group = groups->count;
        status = collection_insert(h, groups->index, hash, key, value(XXEMUL_DOTNET_VALUE_I4, group));
        if (status != XXEMUL_STATUS_OK) return status;
        ++groups->count;
    }
    return linq_add_row(h, &groups->buffers[group], item);
}

static xxemul_status linq_join_key_present(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                          xxemul_dotnet_value key, int *present)
{
    if (collection_nullable(type)) return collection_nullable_read(vm, type, key, &key, present);
    *present = key.kind != XXEMUL_DOTNET_VALUE_OBJECT || key.bits != 0;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_collect_groups(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                         linq_cursor *source, linq_groups *groups)
{
    int join = p->operation == LINQ_JOIN || p->operation == LINQ_GROUP_JOIN, available;
    uint32_t key_selector = join ? p->secondary : p->function;
    uint32_t element_selector = join ? 0 : p->secondary;
    xxemul_dotnet_value item = {0}, key = {0}, projected;
    bcl_root root = {.values = {&item, &key}};
    xxemul_status status = linq_make_index(h, p->collection_type, p->comparer, &groups->index);
    if (status != XXEMUL_STATUS_OK) return status;
    host_root(h, vm, &root);
    while ((status = linq_next(h, vm, source, &item, &available)) == XXEMUL_STATUS_OK && available) {
        status = xxemul_dotnet_vm_invoke_delegate(vm, key_selector, &item, 1, &key);
        if (status != XXEMUL_STATUS_OK) break;
        if (join) {
            int present;
            status = linq_join_key_present(vm, p->key_type, key, &present);
            if (status != XXEMUL_STATUS_OK) break;
            if (!present) continue;
        }
        if (element_selector) {
            status = xxemul_dotnet_vm_invoke_delegate(vm, element_selector, &item, 1, &projected);
            if (status != XXEMUL_STATUS_OK) break;
            item = projected;
        }
        status = linq_add_group_item(h, vm, groups, key, item);
        if (status != XXEMUL_STATUS_OK) break;
    }
    host_unroot(h, &root);
    return status;
}

static xxemul_status linq_publish_groups(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                         const linq_groups *groups, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_type *group_type = p->collection_type, *element = group_type->arguments + 1, *lookup_type;
    linq_plan lookup_plan = {.operation = LINQ_LOOKUP, .input_element = group_type, .element = group_type,
                             .comparer = p->comparer, .lookup = groups->index};
    xxemul_status status;
    size_t i;
    status = xxemul_dotnet_vm_construct_type(vm, linq_lookup, 18, group_type->arguments, 2, &lookup_type);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_dotnet_vm_new_array(vm, group_type->name, groups->count, &lookup_plan.source);
    for (i = 0; status == XXEMUL_STATUS_OK && i < groups->count; ++i) {
        xxemul_dotnet_value group_value = {0};
        linq_plan group_plan = {.operation = LINQ_GROUP, .element = element, .input_element = element,
                                .item = groups->index->entries[i].key};
        status = linq_array_from_rows(vm, &groups->buffers[i], element, &group_plan.source);
        if (status == XXEMUL_STATUS_OK) status = linq_get_plan(h, vm, &group_plan, group_type, &group_value);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, lookup_plan.source, i, group_value);
    }
    return status == XXEMUL_STATUS_OK ? linq_get_plan(h, vm, &lookup_plan, lookup_type, result) : status;
}

static xxemul_status linq_build_lookup(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                       linq_cursor *source, xxemul_dotnet_value *result)
{
    linq_groups groups = {0};
    bcl_root root = {.groups = &groups};
    size_t i;
    xxemul_status status;
    host_root(h, vm, &root);
    status = linq_collect_groups(h, vm, p, source, &groups);
    if (status == XXEMUL_STATUS_OK) status = linq_publish_groups(h, vm, p, &groups, result);
    host_unroot(h, &root);
    if (status != XXEMUL_STATUS_OK && groups.index) bcl_collection_free(h, groups.index);
    for (i = 0; i < groups.count; ++i) linq_cursor_clear(h, &groups.buffers[i]);
    host_free(h, groups.buffers, groups.capacity * sizeof(*groups.buffers));
    return status;
}

static xxemul_status linq_find_group(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                     xxemul_dotnet_value key, xxemul_dotnet_value *result)
{
    uint32_t hash, *link;
    xxemul_status status = collection_find(h, vm, p->lookup, key, &hash, &link);
    if (status != XXEMUL_STATUS_OK) return status;
    if (link && *link)
        return xxemul_dotnet_vm_array_get(vm, p->source, (size_t)p->lookup->entries[*link - 1].value.bits, result);
    *result = object_value(0);
    return XXEMUL_STATUS_OK;
}

static const linq_plan *linq_plan_for(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference)
{
    const bcl_object *record = lookup(h, vm, reference);
    return record && record->kind == BCL_LINQ_SEQUENCE && record->linq ? &record->linq->state.plan : NULL;
}

static xxemul_status linq_next_join(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                    linq_cursor *c, xxemul_dotnet_value *item, int *available)
{
    xxemul_status status;
    const linq_plan *lookup_plan;
    if (!c->initialized) {
        /* As the CLR: the inner sequence is read in full before the first
         * outer item, and the outer one is read even when nothing can match. */
        xxemul_dotnet_value group_lookup = {0};
        status = linq_input(h, c, &c->inner, p->second, p->second_element);
        if (status == XXEMUL_STATUS_OK) status = linq_build_lookup(h, vm, p, c->inner, &group_lookup);
        if (status != XXEMUL_STATUS_OK) return status;
        c->groups = (uint32_t)group_lookup.bits;
        c->initialized = 1;
    }
    lookup_plan = linq_plan_for(h, vm, c->groups);
    if (!lookup_plan) return XXEMUL_STATUS_INVALID_IMAGE;
    for (;;) {
        xxemul_dotnet_value args[2], key, group = {0};
        if (c->matches) {
            size_t length;
            status = xxemul_dotnet_vm_array_length(vm, c->matches, &length);
            if (status != XXEMUL_STATUS_OK) return status;
            if (c->match < length) {
                args[0] = c->outer;
                status = xxemul_dotnet_vm_array_get(vm, c->matches, c->match++, &args[1]);
                if (status != XXEMUL_STATUS_OK) return status;
                *available = 1;
                return xxemul_dotnet_vm_invoke_delegate(vm, p->projection, args, 2, item);
            }
            c->matches = 0;
        }
        status = linq_next(h, vm, c->input, &c->outer, available);
        if (status != XXEMUL_STATUS_OK || !*available) return status;
        status = xxemul_dotnet_vm_invoke_delegate(vm, p->function, &c->outer, 1, &key);
        if (status == XXEMUL_STATUS_OK) status = linq_find_group(h, vm, lookup_plan, key, &group);
        if (status != XXEMUL_STATUS_OK) return status;
        if (p->operation == LINQ_GROUP_JOIN) {
            if (!group.bits) {
                uint32_t empty;
                status = xxemul_dotnet_vm_new_array(vm, p->second_element->name, 0, &empty);
                if (status != XXEMUL_STATUS_OK) return status;
                group = object_value(empty);
            }
            args[0] = c->outer;
            args[1] = group;
            return xxemul_dotnet_vm_invoke_delegate(vm, p->projection, args, 2, item);
        }
        if (group.bits) {
            const linq_plan *matched = linq_plan_for(h, vm, (uint32_t)group.bits);
            if (!matched) return XXEMUL_STATUS_INVALID_IMAGE;
            c->matches = matched->source;
            c->match = 0;
        }
    }
}

static xxemul_status linq_next_grouped(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                       linq_cursor *c, xxemul_dotnet_value *item, int *available)
{
    xxemul_status status;
    if (p->operation == LINQ_GROUP || p->operation == LINQ_LOOKUP)
        return linq_next(h, vm, c->input, item, available);
    if (p->operation == LINQ_JOIN || p->operation == LINQ_GROUP_JOIN)
        return linq_next_join(h, vm, p, c, item, available);
    if (!c->initialized) {
        xxemul_dotnet_value group_lookup = {0};
        const linq_plan *lookup_plan;
        status = linq_build_lookup(h, vm, p, c->input, &group_lookup);
        if (status != XXEMUL_STATUS_OK) return status;
        c->groups = (uint32_t)group_lookup.bits;
        lookup_plan = linq_plan_for(h, vm, c->groups);
        if (!lookup_plan) return XXEMUL_STATUS_INVALID_IMAGE;
        status = linq_input(h, c, &c->inner, lookup_plan->source, p->collection_type);
        if (status != XXEMUL_STATUS_OK) return status;
        c->initialized = 1;
    }
    status = linq_next(h, vm, c->inner, item, available);
    if (status == XXEMUL_STATUS_OK && *available && p->projection) {
        const linq_plan *group = linq_plan_for(h, vm, (uint32_t)item->bits);
        xxemul_dotnet_value args[2];
        if (!group) return XXEMUL_STATUS_INVALID_IMAGE;
        args[0] = group->item;
        args[1] = object_value(group->source);
        return xxemul_dotnet_vm_invoke_delegate(vm, p->projection, args, 2, item);
    }
    return status;
}

static xxemul_status linq_materialize(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *cursor,
                                      const xxemul_dotnet_type *element, const xxemul_dotnet_type *list_type,
                                      xxemul_dotnet_value *result)
{
    linq_cursor buffer = {0};
    bcl_object *record = NULL;
    xxemul_dotnet_value item = {0};
    uint32_t list = 0;
    bcl_root root = {.values = {&item}, .reference = &list, .cursor = &buffer};
    xxemul_status status;
    int available = 0;
    uint32_t array;
    if (list_type) {
        const char *definition = "System.Collections.Generic.List`1";
        const xxemul_dotnet_type *type;
        if (!collection_type_is(list_type->name, definition)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = xxemul_dotnet_vm_construct_type(vm, definition, 18, element, 1, &type);
        if (status != XXEMUL_STATUS_OK) return status;
        status = new_host_object(h, vm, type->name, BCL_COLLECTION, &record);
        if (status != XXEMUL_STATUS_OK) return status;
        record->collection = host_alloc(h, sizeof(*record->collection));
        if (!record->collection) return XXEMUL_STATUS_LIMIT_REACHED;
        record->collection->kind = COLLECTION_LIST;
        record->collection->type = type;
        list = record->reference;
    }
    host_root(h, vm, &root);
    while ((status = linq_next(h, vm, cursor, &item, &available)) == XXEMUL_STATUS_OK && available) {
        status = record ? collection_append(h, record->collection, item) : linq_add_row(h, &buffer, item);
        if (status != XXEMUL_STATUS_OK) break;
    }
    host_unroot(h, &root);
    if (status == XXEMUL_STATUS_OK) {
        if (record) *result = object_value(record->reference);
        else {
            status = linq_array_from_rows(vm, &buffer, element, &array);
            if (status == XXEMUL_STATUS_OK) *result = object_value(array);
        }
    }
    linq_cursor_clear(h, &buffer);
    return status;
}

static xxemul_status linq_to_dictionary(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *cursor,
                                        const linq_plan *p, const xxemul_dotnet_type *type, xxemul_dotnet_value *result)
{
    bcl_object *record;
    bcl_collection *dictionary;
    xxemul_dotnet_value item = {0}, key = {0}, projected;
    uint32_t created = 0;
    bcl_root root = {.values = {&item, &key}, .reference = &created};
    xxemul_status status;
    int available;
    const char *definition = "System.Collections.Generic.Dictionary`2";
    if (type->argument_count != 2 || !collection_type_is(type->name, definition)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_dotnet_vm_construct_type(vm, definition, 18, type->arguments, 2, &type);
    if (status != XXEMUL_STATUS_OK) return status;
    status = new_host_object(h, vm, type->name, BCL_COLLECTION, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    dictionary = host_alloc(h, sizeof(*dictionary));
    if (!dictionary) return XXEMUL_STATUS_LIMIT_REACHED;
    dictionary->kind = COLLECTION_DICTIONARY;
    dictionary->type = type;
    dictionary->comparer = p->comparer;
    record->collection = dictionary;
    created = record->reference;
    host_root(h, vm, &root);
    while ((status = linq_next(h, vm, cursor, &item, &available)) == XXEMUL_STATUS_OK && available) {
        uint32_t hash = 0, *link = NULL;
        status = xxemul_dotnet_vm_invoke_delegate(vm, p->function, &item, 1, &key);
        if (status != XXEMUL_STATUS_OK) break;
        if (p->secondary) {
            status = xxemul_dotnet_vm_invoke_delegate(vm, p->secondary, &item, 1, &projected);
            if (status != XXEMUL_STATUS_OK) break;
            item = projected;
        }
        status = collection_check_key(vm, dictionary, key);
        if (status == XXEMUL_STATUS_OK) status = collection_find(h, vm, dictionary, key, &hash, &link);
        if (status == XXEMUL_STATUS_OK && link && *link) status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        if (status == XXEMUL_STATUS_OK) status = collection_insert(h, dictionary, hash, key, item);
        if (status != XXEMUL_STATUS_OK) break;
    }
    host_unroot(h, &root);
    if (status == XXEMUL_STATUS_OK) *result = object_value(record->reference);
    return status;
}

static xxemul_status linq_to_keyed(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, int dictionary,
                                   const xxemul_dotnet_signature *signature, const xxemul_dotnet_value *a,
                                   size_t count, xxemul_dotnet_value *result)
{
    linq_plan plan = {.operation = LINQ_LOOKUP};
    linq_cursor cursor = {0};
    bcl_root root = {.values = {result}, .cursor = &cursor};
    xxemul_status status;
    if (count < 2 || !linq_sequence_type(signature->parameters)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    cursor.element = plan.input_element = signature->parameters[0].arguments;
    status = linq_source(vm, a[0], &cursor.source);
    if (status == XXEMUL_STATUS_OK) status = linq_group_arguments(vm, &plan, signature, a, count);
    host_root(h, vm, &root);
    if (status == XXEMUL_STATUS_OK) {
        if (dictionary) status = linq_to_dictionary(h, vm, &cursor, &plan, &signature->return_type, result);
        else status = linq_build_lookup(h, vm, &plan, &cursor, result);
    }
    status = linq_finish(h, vm, &cursor, status);
    host_unroot(h, &root);
    linq_cursor_clear(h, &cursor);
    return status;
}

static xxemul_status linq_aggregate(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                    const xxemul_dotnet_signature *signature, const xxemul_dotnet_value *a,
                                    size_t count, xxemul_dotnet_value *result)
{
    linq_cursor cursor = {0};
    xxemul_dotnet_value state = {0}, item = {0};
    bcl_root root = {.values = {&state, &item}, .cursor = &cursor};
    xxemul_status status;
    uint32_t accumulator = 0, projection = 0;
    size_t index = count == 2 ? 1u : 2u;
    int available;
    if (count < 2 || count > 4 || !linq_sequence_type(signature->parameters) ||
        !linq_func(signature->parameters + index, 3) ||
        (count == 4 && !linq_func(signature->parameters + 3, 2))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    cursor.element = signature->parameters[0].arguments;
    status = linq_source(vm, a[0], &cursor.source);
    if (status == XXEMUL_STATUS_OK) status = linq_delegate(vm, a[index], &accumulator);
    if (status == XXEMUL_STATUS_OK && count == 4) status = linq_delegate(vm, a[3], &projection);
    if (status != XXEMUL_STATUS_OK) return status;
    host_root(h, vm, &root);
    if (count == 2) {
        status = linq_next(h, vm, &cursor, &state, &available);
        if (status == XXEMUL_STATUS_OK && !available)
            status = xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "Sequence contains no elements", NULL);
    } else state = a[1];
    while (status == XXEMUL_STATUS_OK) {
        status = linq_next(h, vm, &cursor, &item, &available);
        if (status != XXEMUL_STATUS_OK || !available) break;
        {
            xxemul_dotnet_value arguments[] = {state, item};
            status = xxemul_dotnet_vm_invoke_delegate(vm, accumulator, arguments, 2, &state);
        }
    }
    status = linq_finish(h, vm, &cursor, status);
    host_unroot(h, &root);
    linq_cursor_clear(h, &cursor);
    if (status == XXEMUL_STATUS_OK) {
        if (projection) status = xxemul_dotnet_vm_invoke_delegate(vm, projection, &state, 1, result);
        else *result = state;
    }
    return status;
}

typedef enum linq_terminal_operation {
    LINQ_ANY = 1, LINQ_ALL, LINQ_COUNT, LINQ_LONG_COUNT, LINQ_FIRST, LINQ_FIRST_DEFAULT,
    LINQ_LAST, LINQ_LAST_DEFAULT, LINQ_SINGLE, LINQ_SINGLE_DEFAULT, LINQ_ELEMENT, LINQ_ELEMENT_DEFAULT,
    LINQ_CONTAINS, LINQ_ARRAY, LINQ_LIST, LINQ_SUM, LINQ_MIN, LINQ_MAX, LINQ_AVERAGE
} linq_terminal_operation;

static xxemul_status linq_value_equal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                      xxemul_dotnet_value a, xxemul_dotnet_value b, unsigned depth, int *equal);

static xxemul_status linq_scan(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *cursor,
                               linq_terminal_operation operation, const xxemul_dotnet_type *element, uint32_t predicate,
                               xxemul_dotnet_value operand, xxemul_dotnet_value *result, bcl_root *root)
{
    xxemul_dotnet_value item = {0}, matched, candidate = xxemul_dotnet_vm_default_value(vm, element);
    xxemul_status status;
    uint64_t matches = 0;
    int64_t index = 0;
    int available = 0;
    root->values[1] = &item;
    root->values[2] = &candidate;
    if (operation == LINQ_ELEMENT || operation == LINQ_ELEMENT_DEFAULT) {
        if (!integer(operand, &index)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (index < 0) goto ended;
    }
    while ((status = linq_next(h, vm, cursor, &item, &available)) == XXEMUL_STATUS_OK && available) {
        if (predicate) {
            status = xxemul_dotnet_vm_invoke_delegate(vm, predicate, &item, 1, &matched);
            if (status != XXEMUL_STATUS_OK) return status;
            if (operation == LINQ_ALL) {
                if (!matched.bits) break;
            } else if (!matched.bits) continue;
        }
        if (operation == LINQ_CONTAINS) {
            int equal;
            status = linq_value_equal(h, vm, element, item, operand, 0, &equal);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!equal) continue;
        }
        if ((operation == LINQ_ELEMENT || operation == LINQ_ELEMENT_DEFAULT) && index-- > 0) continue;
        ++matches;
        candidate = item;
        if (operation == LINQ_ANY || operation == LINQ_CONTAINS || operation == LINQ_FIRST || operation == LINQ_FIRST_DEFAULT ||
            operation == LINQ_ELEMENT || operation == LINQ_ELEMENT_DEFAULT) break;
        /* As the CLR: Single with a predicate reads the whole sequence first. */
        if ((operation == LINQ_SINGLE || operation == LINQ_SINGLE_DEFAULT) && matches > 1 && !predicate)
            return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
                "Sequence contains more than one element", NULL);
        if ((operation == LINQ_COUNT && matches > INT32_MAX) || matches > INT64_MAX)
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
    }
    if (status != XXEMUL_STATUS_OK) return status;
    if ((operation == LINQ_SINGLE || operation == LINQ_SINGLE_DEFAULT) && matches > 1)
        return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", predicate ?
            "Sequence contains more than one matching element" : "Sequence contains more than one element", NULL);
ended:
    switch (operation) {
        case LINQ_ANY: case LINQ_CONTAINS: *result = value(XXEMUL_DOTNET_VALUE_I4, matches != 0); break;
        case LINQ_ALL: *result = value(XXEMUL_DOTNET_VALUE_I4, !available); break;
        case LINQ_COUNT: *result = value(XXEMUL_DOTNET_VALUE_I4, matches); break;
        case LINQ_LONG_COUNT: *result = value(XXEMUL_DOTNET_VALUE_I8, matches); break;
        case LINQ_ELEMENT:
            if (!matches) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            *result = candidate;
            break;
        case LINQ_FIRST: case LINQ_SINGLE: case LINQ_LAST:
            if (!matches) return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", predicate ?
                "Sequence contains no matching element" : "Sequence contains no elements", NULL);
            *result = candidate;
            break;
        default: *result = candidate; break;
    }
    return XXEMUL_STATUS_OK;
}

static int linq_nullable(const xxemul_dotnet_type *type)
{
    return type->argument_count == 1 && collection_type_is(type->name, "System.Nullable`1");
}

static xxemul_status linq_numeric(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_cursor *cursor,
                                  linq_terminal_operation operation, const xxemul_dotnet_type *input_type,
                                  const xxemul_dotnet_type *output_type, uint32_t selector, xxemul_dotnet_value *result,
                                  bcl_root *root)
{
    int nullable = linq_nullable(input_type), minimum = operation == LINQ_MIN;
    int total = operation == LINQ_SUM || operation == LINQ_AVERAGE;
    const xxemul_dotnet_type *scalar = nullable ? input_type->arguments : input_type;
    const xxemul_dotnet_type *output = linq_nullable(output_type) ? output_type->arguments : output_type;
    int floating = scalar->element_type == 12 || scalar->element_type == 13;
    int decimal = !strcmp(scalar->name, decimal_type.name);
    int64_t sum = 0, terms = 0;
    double real_sum = 0.0;
    decimal_number decimal_sum = {0};
    xxemul_dotnet_value best = xxemul_dotnet_vm_default_value(vm, scalar);
    xxemul_dotnet_value item = {0}, projected;
    int available;
    xxemul_status status;
    root->values[1] = &item;
    root->values[2] = &best;
    if (total && scalar->element_type != 8 && scalar->element_type != 10 && !floating && !decimal)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    while ((status = linq_next(h, vm, cursor, &item, &available)) == XXEMUL_STATUS_OK && available) {
        if (selector) {
            status = xxemul_dotnet_vm_invoke_delegate(vm, selector, &item, 1, &projected);
            if (status != XXEMUL_STATUS_OK) return status;
            item = projected;
        }
        if (nullable) {
            xxemul_dotnet_value present;
            status = xxemul_dotnet_vm_struct_field(vm, input_type, &item, &collection_bool, 0, 0, &present);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!present.bits) continue;
            status = xxemul_dotnet_vm_struct_field(vm, input_type, &item, scalar, 1, 0, &projected);
            if (status != XXEMUL_STATUS_OK) return status;
            item = projected;
        }
        if (item.kind == XXEMUL_DOTNET_VALUE_OBJECT && !item.bits) continue;
        if (!total) {
            int32_t order = 0;
            if (terms) {
                status = collection_order_by(h, vm, scalar, 0, item, best, &order);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            if (!terms || (minimum ? order < 0 : order > 0)) best = item;
        } else if (decimal) {
            decimal_number operand;
            status = decimal_load(vm, item, &operand);
            if (status == XXEMUL_STATUS_OK) status = decimal_add_number(vm, decimal_sum, operand, 0, &decimal_sum);
            if (status != XXEMUL_STATUS_OK) return status;
        } else if (floating) {
            double f;
            memcpy(&f, &item.bits, sizeof(f));
            real_sum += f;
        } else {
            int64_t n;
            if (!integer(item, &n)) return XXEMUL_STATUS_DECODE_ERROR;
            if ((n > 0 && sum > INT64_MAX - n) || (n < 0 && sum < INT64_MIN - n))
                return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            sum += n;
            if (operation == LINQ_SUM && output->element_type == 8 && (sum < INT32_MIN || sum > INT32_MAX))
                return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        }
        if (terms == INT64_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        ++terms;
    }
    if (status != XXEMUL_STATUS_OK) return status;
    if (!terms && operation != LINQ_SUM) {
        *result = xxemul_dotnet_vm_default_value(vm, output_type);
        if (nullable || result->kind == XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_OK;
        return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "Sequence contains no elements", NULL);
    }
    if (total && decimal) {
        if (operation == LINQ_AVERAGE) {
            decimal_number denominator = {.coefficient = {{(uint32_t)terms, (uint32_t)((uint64_t)terms >> 32)}}};
            status = decimal_divide(vm, &decimal_sum, &denominator, &best);
        } else status = decimal_result(vm, &decimal_sum, &best);
        if (status != XXEMUL_STATUS_OK) return status;
    } else if (operation == LINQ_AVERAGE || (operation == LINQ_SUM && floating)) {
        double number = operation == LINQ_AVERAGE ? (floating ? real_sum : (double)sum) / (double)terms : real_sum;
        uint64_t bits;
        if (output->element_type == 12) number = (double)(float)number;
        memcpy(&bits, &number, sizeof(bits));
        best = value(XXEMUL_DOTNET_VALUE_F, bits);
    } else if (operation == LINQ_SUM) {
        best = output->element_type == 10 ? value(XXEMUL_DOTNET_VALUE_I8, (uint64_t)sum) : value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)sum);
    }
    if (linq_nullable(output_type)) {
        xxemul_dotnet_value present = value(XXEMUL_DOTNET_VALUE_I4, 1);
        *result = xxemul_dotnet_vm_default_value(vm, output_type);
        status = xxemul_dotnet_vm_struct_field(vm, output_type, result, output, 1, 1, &best);
        if (status != XXEMUL_STATUS_OK) return status;
        return xxemul_dotnet_vm_struct_field(vm, output_type, result, &collection_bool, 0, 1, &present);
    }
    *result = best;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_terminal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, linq_terminal_operation operation,
                                   const xxemul_dotnet_signature *signature, const xxemul_dotnet_value *a, size_t count,
                                   xxemul_dotnet_value *result)
{
    const xxemul_dotnet_type *sequence = signature->parameters, *element;
    linq_cursor cursor = {0};
    xxemul_dotnet_value operand = {0};
    bcl_root root = {.values = {result}, .cursor = &cursor};
    xxemul_status status;
    uint32_t function = 0;
    if (count < 1 || count > 2 || ((operation == LINQ_ARRAY || operation == LINQ_LIST) && count != 1) ||
        ((operation == LINQ_ALL || operation == LINQ_CONTAINS || operation == LINQ_ELEMENT || operation == LINQ_ELEMENT_DEFAULT) && count != 2))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = linq_source(vm, a[0], &cursor.source);
    if (status != XXEMUL_STATUS_OK) return status;
    if (sequence->argument_count != 1 || (!collection_type_is(sequence->name, linq_enumerable) &&
        !(operation == LINQ_SUM && collection_type_is(sequence->name, "System.Linq.ParallelQuery`1"))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    element = sequence->arguments;
    cursor.element = element;
    if (count == 2) {
        operand = a[1];
        if (operation != LINQ_CONTAINS && operation != LINQ_ELEMENT && operation != LINQ_ELEMENT_DEFAULT) {
            status = linq_delegate(vm, a[1], &function);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    if (operation == LINQ_CONTAINS) {
        int handled;
        status = collection_own_contains(h, vm, cursor.source, a[1], result, &handled);
        if (status != XXEMUL_STATUS_OK || handled) return status;
    }
    if (operation >= LINQ_SUM && function) {
        const xxemul_dotnet_type *selector_type = sequence + 1;
        if (selector_type->argument_count != 2 || !collection_type_is(selector_type->name, "System.Func`2"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        element = selector_type->arguments + 1;
    }
    host_root(h, vm, &root);
    if (operation >= LINQ_SUM)
        status = linq_numeric(h, vm, &cursor, operation, element, &signature->return_type, function, result, &root);
    else if (operation == LINQ_ARRAY || operation == LINQ_LIST)
        status = linq_materialize(h, vm, &cursor, element, operation == LINQ_LIST ? &signature->return_type : NULL, result);
    else status = linq_scan(h, vm, &cursor, operation, element, function, operand, result, &root);
    /* The result stays rooted while the enumerators are disposed. */
    root.values[1] = root.values[2] = NULL;
    status = linq_finish(h, vm, &cursor, status);
    host_unroot(h, &root);
    linq_cursor_clear(h, &cursor);
    return status;
}

static const xxemul_dotnet_type empty_value_tuple = {.element_type = 17, .name = "System.ValueTuple", .supported = 1};

static const xxemul_dotnet_type *tuple_type(xxemul_dotnet_vm *vm, const char *name)
{
    const char *arity;
    const xxemul_dotnet_type *type;
    if (!name) return NULL;
    if (!strcmp(name, empty_value_tuple.name)) return &empty_value_tuple;
    if (!strncmp(name, "System.Tuple`", sizeof("System.Tuple`") - 1)) arity = name + sizeof("System.Tuple`") - 1;
    else if (!strncmp(name, "System.ValueTuple`", sizeof("System.ValueTuple`") - 1)) arity = name + sizeof("System.ValueTuple`") - 1;
    else return NULL;
    if (*arity < '1' || *arity > '8' || arity[1] != '<') return NULL;
    type = xxemul_dotnet_vm_closed_type(vm, name);
    return type && (type->token >> 24) != 2 && type->argument_count == *arity - '0' ? type : NULL;
}

static const xxemul_dotnet_type *tuple_object_type(xxemul_dotnet_vm *vm, xxemul_dotnet_value object)
{
    if (object.kind != XXEMUL_DOTNET_VALUE_OBJECT || !object.bits) return NULL;
    return tuple_type(vm, xxemul_dotnet_vm_object_type(vm, (uint32_t)object.bits));
}

static xxemul_status tuple_field(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                 xxemul_dotnet_value *tuple, size_t index, int store, xxemul_dotnet_value *item)
{
    bcl_object *record;
    if (type->element_type == 17) return xxemul_dotnet_vm_struct_field(vm, type, tuple, &type->arguments[index], index, store, item);
    if (tuple->kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!tuple->bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
    record = lookup(h, vm, (uint32_t)tuple->bits);
    if (!record || record->kind != BCL_TUPLE || !record->linq) return XXEMUL_STATUS_INVALID_IMAGE;
    if (store) record->linq->state.tuple[index] = *item;
    else *item = record->linq->state.tuple[index];
    return XXEMUL_STATUS_OK;
}

static xxemul_status tuple_init(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                xxemul_dotnet_value *tuple, const xxemul_dotnet_value *items)
{
    size_t i;
    xxemul_status status;
    if (type->argument_count == 8) {
        const xxemul_dotnet_type *rest = tuple_type(vm, type->arguments[7].name);
        if (!rest || rest->element_type != type->element_type || (type->element_type == 18 && !items[7].bits))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    }
    if (type->element_type != 17) {
        bcl_object *record = attach(h, vm, (uint32_t)tuple->bits, BCL_TUPLE);
        if (!record) return XXEMUL_STATUS_LIMIT_REACHED;
        status = linq_attach(h, record);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    for (i = 0; i < type->argument_count; ++i) {
        xxemul_dotnet_value item = items[i];
        status = tuple_field(h, vm, type, tuple, i, 1, &item);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status tuple_new(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                               const xxemul_dotnet_value *items, xxemul_dotnet_value *result)
{
    if (type->element_type == 17) *result = xxemul_dotnet_vm_default_value(vm, type);
    else {
        uint32_t reference;
        xxemul_status status = xxemul_dotnet_vm_new_object(vm, type->name, &reference);
        if (status != XXEMUL_STATUS_OK) return status;
        *result = object_value(reference);
    }
    return tuple_init(h, vm, type, result, items);
}

static xxemul_status tuple_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                  xxemul_dotnet_value tuple, bcl_object *buffer, unsigned depth)
{
    size_t i;
    if (depth >= 64) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < type->argument_count; ++i) {
        const xxemul_dotnet_type *field_type = type->arguments + i;
        const xxemul_dotnet_type *nested;
        xxemul_dotnet_value item;
        xxemul_status status = tuple_field(h, vm, type, &tuple, i, 0, &item);
        char *text;
        size_t length;
        uint8_t primitive;
        if (status != XXEMUL_STATUS_OK) return status;
        if (i && (status = format_append(h, buffer, ", ", 2, 0, 0)) != XXEMUL_STATUS_OK) return status;
        nested = tuple_type(vm, field_type->name);
        if (!nested) nested = tuple_object_type(vm, item);
        if (nested && (item.kind != XXEMUL_DOTNET_VALUE_OBJECT || item.bits)) {
            if (i != 7 && (status = format_append(h, buffer, "(", 1, 0, 0)) != XXEMUL_STATUS_OK) return status;
            status = tuple_format(h, vm, nested, item, buffer, depth + 1);
            if (status == XXEMUL_STATUS_OK && i != 7) status = format_append(h, buffer, ")", 1, 0, 0);
            if (status != XXEMUL_STATUS_OK) return status;
            continue;
        }
        primitive = collection_primitive(field_type);
        if (primitive) status = primitive_string(h, vm, primitive, item, 0, NULL, 0, &text, &length);
        else {
            if (item.kind != XXEMUL_DOTNET_VALUE_OBJECT) {
                uint32_t reference;
                status = xxemul_dotnet_vm_box(vm, field_type->name, item, &reference);
                if (status != XXEMUL_STATUS_OK) return status;
                item = object_value(reference);
            }
            status = stringify(h, vm, item, &text, &length);
        }
        if (status != XXEMUL_STATUS_OK) return status;
        status = format_append(h, buffer, text, length, 0, 0);
        host_free(h, text, length + 1);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status tuple_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                  xxemul_dotnet_value tuple, char **text, size_t *length)
{
    bcl_object buffer = {0};
    xxemul_status status = format_append(h, &buffer, "(", 1, 0, 0);
    if (status == XXEMUL_STATUS_OK) status = tuple_format(h, vm, type, tuple, &buffer, 0);
    if (status == XXEMUL_STATUS_OK) status = format_append(h, &buffer, ")", 1, 0, 0);
    if (status == XXEMUL_STATUS_OK) {
        *length = buffer.length;
        *text = host_string(h, (const char *)buffer.bytes, buffer.length);
        if (!*text) status = XXEMUL_STATUS_LIMIT_REACHED;
    }
    host_free(h, buffer.bytes, buffer.capacity);
    return status;
}

static xxemul_status bcl_tuple_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value item,
                                      char **text, size_t *length, int *handled)
{
    const xxemul_dotnet_type *type = tuple_object_type(vm, item);
    *handled = type != NULL;
    return type ? tuple_string(h, vm, type, item, text, length) : XXEMUL_STATUS_OK;
}

static xxemul_status tuple_equal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                 xxemul_dotnet_value left, xxemul_dotnet_value right, unsigned depth, int *equal)
{
    size_t i;
    if (depth >= 64) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < type->argument_count; ++i) {
        const xxemul_dotnet_type *field_type = &type->arguments[i];
        xxemul_dotnet_value a, b;
        xxemul_status status = tuple_field(h, vm, type, &left, i, 0, &a);
        if (status != XXEMUL_STATUS_OK) return status;
        status = tuple_field(h, vm, type, &right, i, 0, &b);
        if (status != XXEMUL_STATUS_OK) return status;
        status = linq_value_equal(h, vm, field_type, a, b, depth + 1, equal);
        if (status != XXEMUL_STATUS_OK || !*equal) return status;
    }
    *equal = 1;
    return XXEMUL_STATUS_OK;
}

static xxemul_status linq_value_equal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                      xxemul_dotnet_value a, xxemul_dotnet_value b, unsigned depth, int *equal)
{
    const xxemul_dotnet_type *nested = a.kind == XXEMUL_DOTNET_VALUE_OBJECT ? tuple_object_type(vm, a) : tuple_type(vm, type->name);
    if (depth >= 64) return XXEMUL_STATUS_LIMIT_REACHED;
    if (nested) {
        if (a.kind == XXEMUL_DOTNET_VALUE_OBJECT && tuple_object_type(vm, b) != nested) {
            *equal = 0;
            return XXEMUL_STATUS_OK;
        }
        return tuple_equal(h, vm, nested, a, b, depth, equal);
    }
    if (linq_nullable(type)) {
        xxemul_dotnet_value a_present, b_present = {0}, left, right = {0};
        xxemul_status status = xxemul_dotnet_vm_struct_field(vm, type, &a, &collection_bool, 0, 0, &a_present);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, type, &b, &collection_bool, 0, 0, &b_present);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!a_present.bits || !b_present.bits) {
            *equal = a_present.bits == b_present.bits;
            return XXEMUL_STATUS_OK;
        }
        status = xxemul_dotnet_vm_struct_field(vm, type, &a, type->arguments, 1, 0, &left);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, type, &b, type->arguments, 1, 0, &right);
        if (status != XXEMUL_STATUS_OK) return status;
        return linq_value_equal(h, vm, type->arguments, left, right, depth + 1, equal);
    }
    return collection_equal(vm, type, a, b, equal);
}

static xxemul_status bcl_tuple_equal(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     xxemul_dotnet_value left, xxemul_dotnet_value right, int *equal, int *handled)
{
    const xxemul_dotnet_type *actual = left.kind == XXEMUL_DOTNET_VALUE_OBJECT ? tuple_object_type(vm, left) :
        tuple_type(vm, type->name);
    xxemul_dotnet_bcl_host *h;
    *handled = actual != NULL;
    if (!actual) return XXEMUL_STATUS_OK;
    if (left.kind != right.kind || (right.kind == XXEMUL_DOTNET_VALUE_OBJECT && tuple_object_type(vm, right) != actual)) {
        *equal = 0;
        return XXEMUL_STATUS_OK;
    }
    h = xxemul_dotnet_vm_bcl_context(vm);
    return h ? tuple_equal(h, vm, actual, left, right, 0, equal) : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status tuple_hash(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                 xxemul_dotnet_value tuple, int for_table, unsigned depth, uint32_t *hash)
{
    size_t i;
    uint32_t combined = 0;
    if (depth >= 64) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < type->argument_count; ++i) {
        const xxemul_dotnet_type *field_type = type->arguments + i, *nested;
        xxemul_dotnet_value field;
        uint32_t word;
        xxemul_status status = tuple_field(h, vm, type, &tuple, i, 0, &field);
        if (status != XXEMUL_STATUS_OK) return status;
        nested = field.kind == XXEMUL_DOTNET_VALUE_OBJECT ? tuple_object_type(vm, field) : tuple_type(vm, field_type->name);
        if (nested) status = tuple_hash(h, vm, nested, field, for_table, depth + 1, &word);
        else status = collection_hash(vm, field_type, field, for_table, &word);
        if (status != XXEMUL_STATUS_OK) return status;
        combined = (combined * UINT32_C(33)) ^ word;
    }
    *hash = combined;
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_tuple_hash(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                    xxemul_dotnet_value item, int for_table, uint32_t *hash, int *handled)
{
    const xxemul_dotnet_type *actual = item.kind == XXEMUL_DOTNET_VALUE_OBJECT ? tuple_object_type(vm, item) :
        tuple_type(vm, type->name);
    xxemul_dotnet_bcl_host *h;
    *handled = actual != NULL;
    if (!actual) return XXEMUL_STATUS_OK;
    if (!for_table && (actual->element_type == 17 || actual->argument_count > 3)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    h = xxemul_dotnet_vm_bcl_context(vm);
    return h ? tuple_hash(h, vm, actual, item, for_table, 0, hash) : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status tuple_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                const xxemul_dotnet_type *type, const char *return_name, const xxemul_dotnet_value *a,
                                size_t count, xxemul_dotnet_value *result)
{
    xxemul_status status;
    xxemul_dotnet_value receiver;
    const char *name = m->name;
    if (!m->has_this && !strcmp(name, "Create") && (!strcmp(m->type_name, "System.Tuple") || !strcmp(m->type_name, "System.ValueTuple"))) {
        xxemul_dotnet_value items[8];
        const xxemul_dotnet_type *rest;
        type = tuple_type(vm, return_name);
        if (!type || count != type->argument_count || count > 8) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count < 8) return tuple_new(h, vm, type, a, result);
        rest = tuple_type(vm, type->arguments[7].name);
        if (!rest || rest->argument_count != 1 || rest->element_type != type->element_type) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        memcpy(items, a, 7 * sizeof(*items));
        status = tuple_new(h, vm, rest, a + 7, items + 7);
        return status == XXEMUL_STATUS_OK ? tuple_new(h, vm, type, items, result) : status;
    }
    if (!type || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    receiver = a[0];
    if (!strcmp(name, ".ctor") && count == (size_t)type->argument_count + 1)
        return tuple_init(h, vm, type, &receiver, a + 1);
    if (count == 1 && !strncmp(name, "get_Item", 8) && name[8] >= '1' && name[8] <= '7' && !name[9]) {
        size_t index = (size_t)(name[8] - '1');
        if (index < type->argument_count) return tuple_field(h, vm, type, &receiver, index, 0, result);
    }
    if (count == 1 && !strcmp(name, "get_Rest") && type->argument_count == 8)
        return tuple_field(h, vm, type, &receiver, 7, 0, result);
    if (count == 2 && !strcmp(name, "Equals")) {
        int equal = 0;
        if ((a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT && type->element_type == 17) || tuple_object_type(vm, a[1]) == type) {
            status = tuple_equal(h, vm, type, receiver, a[1], 0, &equal);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        *result = value(XXEMUL_DOTNET_VALUE_I4, equal);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "GetHashCode")) {
        uint32_t hash;
        int handled;
        status = bcl_tuple_hash(vm, type, receiver, 0, &hash, &handled);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!handled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *result = value(XXEMUL_DOTNET_VALUE_I4, hash);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "ToString")) {
        char *text;
        size_t length;
        status = tuple_string(h, vm, type, receiver, &text, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, length, result);
        host_free(h, text, length + 1);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status linq_group_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const linq_plan *p,
                                     const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                     size_t count, xxemul_dotnet_value *result)
{
    if (p->operation == LINQ_GROUP && count == 1 && !strcmp(m->name, "get_Key")) {
        *result = p->item;
        return XXEMUL_STATUS_OK;
    }
    if (p->operation != LINQ_LOOKUP) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 1 && !strcmp(m->name, "get_Count")) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, p->lookup->count);
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && (!strcmp(m->name, "Contains") || !strcmp(m->name, "get_Item"))) {
        xxemul_status status = linq_find_group(h, vm, p, a[1], result);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!strcmp(m->name, "Contains")) *result = value(XXEMUL_DOTNET_VALUE_I4, result->bits != 0);
        else if (!result->bits) {
            uint32_t empty;
            status = xxemul_dotnet_vm_new_array(vm, p->element->arguments[1].name, 0, &empty);
            if (status == XXEMUL_STATUS_OK) *result = object_value(empty);
        }
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status linq_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                               const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result, int *handled)
{
    static const char *const queries[] = {
        NULL, "Where", "Select", "Skip", "Take", "Concat", "Empty", "Range", "Repeat", "DefaultIfEmpty", "Reverse",
        "OrderBy", "OrderByDescending", "ThenBy", "ThenByDescending", "TakeWhile", "Zip", "SelectMany",
        "Distinct", "Union", "Except", "Intersect", "GroupBy", "Join", "GroupJoin"
    };
    static const char *const terminals[] = {
        NULL, "Any", "All", "Count", "LongCount", "First", "FirstOrDefault", "Last", "LastOrDefault", "Single", "SingleOrDefault",
        "ElementAt", "ElementAtOrDefault", "Contains", "ToArray", "ToList", "Sum", "Min", "Max", "Average"
    };
    const xxemul_dotnet_type *type;
    const char *return_name = strrchr(m->signature, ')');
    *handled = 0;
    if (!return_name) return XXEMUL_STATUS_OK;
    ++return_name;
    if (!m->has_this && !strcmp(m->type_name, "System.Linq.Enumerable")) {
        const xxemul_dotnet_signature *signature = linq_signature(m);
        size_t i;
        *handled = 1;
        if (count != signature->parameter_count) return XXEMUL_STATUS_INVALID_IMAGE;
        for (i = 1; i < sizeof(queries) / sizeof(*queries); ++i) {
            if (strcmp(m->name, queries[i])) continue;
            type = &signature->return_type;
            if (type->argument_count != 1 || (!collection_type_is(type->name, linq_enumerable) && !collection_type_is(type->name, linq_ordered)))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return linq_query(h, vm, (linq_operation)i, signature, a, count, result);
        }
        for (i = 1; i < sizeof(terminals) / sizeof(*terminals); ++i)
            if (!strcmp(m->name, terminals[i])) return linq_terminal(h, vm, (linq_terminal_operation)i, signature, a, count, result);
        if (!strcmp(m->name, "Aggregate")) return linq_aggregate(h, vm, signature, a, count, result);
        if (!strcmp(m->name, "ToDictionary")) return linq_to_keyed(h, vm, 1, signature, a, count, result);
        if (!strcmp(m->name, "ToLookup")) return linq_to_keyed(h, vm, 0, signature, a, count, result);
        if (count == 1 && !strcmp(m->name, "AsEnumerable")) {
            *result = a[0];
            return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (m->has_this && count == 1 && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        (!strncmp(m->type_name, "System.Collections.", sizeof("System.Collections.") - 1) ||
         !strcmp(m->type_name, "System.IDisposable"))) {
        bcl_object *record = lookup(h, vm, (uint32_t)a[0].bits);
        if (record && (record->kind == BCL_LINQ_SEQUENCE || record->kind == BCL_LINQ_ENUMERATOR)) {
            unsigned scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
            xxemul_status status = linq_enumeration(h, vm, record, m, result);
            xxemul_dotnet_vm_collect_callbacks(vm, scope);
            *handled = 1;
            return status;
        }
        if (!strcmp(m->name, "GetEnumerator") && collection_type_is(m->type_name, linq_enumerable)) {
            const xxemul_dotnet_type *returned = &linq_signature(m)->return_type;
            const xxemul_dotnet_type *element;
            unsigned rank;
            int32_t lower;
            element = xxemul_dotnet_vm_array_shape(vm, (uint32_t)a[0].bits, &rank, &lower);
            if (element && rank == 1 && lower == 0 && returned->argument_count == 1) {
                *handled = 1;
                return linq_new_enumerator(h, vm, (uint32_t)a[0].bits, returned->arguments, result);
            }
        }
    }
    if (m->has_this && count && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        (collection_type_is(m->type_name, linq_grouping) || collection_type_is(m->type_name, linq_lookup))) {
        const linq_plan *plan = linq_plan_for(h, vm, (uint32_t)a[0].bits);
        if (plan) {
            *handled = 1;
            return linq_group_call(h, vm, plan, m, a, count, result);
        }
    }
    type = tuple_type(vm, m->type_name);
    if (!type && count && (!strcmp(m->type_name, "System.Object") || !strcmp(m->type_name, "System.ValueType")) &&
        (!strcmp(m->name, "Equals") || !strcmp(m->name, "ToString") || !strcmp(m->name, "GetHashCode")))
        type = tuple_object_type(vm, a[0]);
    if ((type && (m->has_this || !strcmp(m->name, "Equals") || !strcmp(m->name, "Create"))) ||
        (!strcmp(m->type_name, "System.Tuple") && !m->has_this && !strcmp(m->name, "Create"))) {
        *handled = 1;
        return tuple_call(h, vm, m, type, return_name, a, count, result);
    }
    return XXEMUL_STATUS_OK;
}

/* The Enumerable services root what they hold, so the selectors, predicates
 * and comparers that they call can collect. */
static xxemul_status bcl_linq_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                  const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result, int *handled)
{
    unsigned scope = xxemul_dotnet_vm_collect_callbacks(vm, !m->has_this && !strcmp(m->type_name, "System.Linq.Enumerable"));
    xxemul_status status = linq_call(h, vm, m, a, count, result, handled);
    xxemul_dotnet_vm_collect_callbacks(vm, scope);
    return status;
}
