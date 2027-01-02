/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

typedef enum bcl_collection_kind {
    COLLECTION_NONE, COLLECTION_LIST, COLLECTION_DICTIONARY, COLLECTION_SET, COLLECTION_QUEUE, COLLECTION_STACK,
    COLLECTION_SORTED_DICTIONARY, COLLECTION_SORTED_LIST, COLLECTION_SORTED_SET, COLLECTION_LINKED_LIST
} bcl_collection_kind;

typedef struct bcl_collection_entry {
    xxemul_dotnet_value key, value;
    uint32_t hash, next;
    int occupied;
} bcl_collection_entry;

struct bcl_collection {
    bcl_collection_kind kind;
    xxemul_dotnet_vm *vm;
    const xxemul_dotnet_type *type, *pair_type;
    xxemul_dotnet_value *items;
    bcl_collection_entry *entries;
    uint32_t *buckets;
    xxemul_dotnet_value lower, upper;
    uint32_t capacity, count, used, free_slot, head, tail, version, comparer, owner, range_source;
    uint32_t room; /* SortedList<,>.Capacity */
};

static const xxemul_dotnet_type collection_object = {.element_type = 0x1c, .name = "System.Object", .supported = 1};
static const xxemul_dotnet_type collection_int = {.element_type = 8, .name = "System.Int32", .supported = 1};
static const xxemul_dotnet_type collection_bool = {.element_type = 2, .name = "System.Boolean", .supported = 1};
static const xxemul_dotnet_type collection_string = {.element_type = 14, .name = "System.String", .supported = 1};
static uint8_t collection_primitive(const xxemul_dotnet_type *type);
static xxemul_status linq_each(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source,
                               const xxemul_dotnet_type *element, xxemul_status (*consume)(void *, xxemul_dotnet_value, int *),
                               void *context);
static xxemul_status linq_new_enumerator(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source,
                                        const xxemul_dotnet_type *element, xxemul_dotnet_value *result);
static xxemul_status bcl_tuple_equal(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     xxemul_dotnet_value left, xxemul_dotnet_value right, int *equal, int *handled);
static xxemul_status bcl_tuple_hash(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                    xxemul_dotnet_value item, int for_table, uint32_t *hash, int *handled);

enum { COLLECTION_ORDINAL = 1, COLLECTION_ORDINAL_IGNORE_CASE, COLLECTION_COMPARISON /* of Comparer<T>.Create: source is the delegate */ };
enum { COLLECTION_RESTARTS = 4 };
enum { COLLECTION_KEYS = 1, COLLECTION_VALUES, COLLECTION_READONLY, COLLECTION_REVERSED };

static int collection_type_is(const char *name, const char *definition)
{
    size_t n = strlen(definition);
    return !strncmp(name, definition, n) && name[n] == '<';
}

/* Match a nested member of the generic definition, never a type argument. */
static int collection_type_has(const char *name, const char *member)
{
    const char *arguments = strchr(name, '<'), *at = strstr(name, member);
    return at && (!arguments || at < arguments);
}

/* The last top-level parameter of "(A,B<C,D>)R". */
static const char *collection_last_parameter(const char *signature)
{
    const char *last = signature + (*signature == '(');
    unsigned depth = 0;
    for (; *signature && (*signature != ')' || depth); ++signature) {
        if (*signature == '<' || *signature == '[') ++depth;
        else if ((*signature == '>' || *signature == ']') && depth) --depth;
        else if (*signature == ',' && !depth) last = signature + 1;
    }
    return last;
}

static bcl_collection_kind collection_kind(const char *name)
{
    if (collection_type_is(name, "System.Collections.Generic.List`1")) return COLLECTION_LIST;
    if (collection_type_is(name, "System.Collections.Concurrent.ConcurrentDictionary`2")) return COLLECTION_DICTIONARY;
    if (collection_type_is(name, "System.Collections.Generic.Dictionary`2")) return COLLECTION_DICTIONARY;
    if (collection_type_is(name, "System.Collections.Generic.HashSet`1")) return COLLECTION_SET;
    if (collection_type_is(name, "System.Collections.Generic.Queue`1")) return COLLECTION_QUEUE;
    if (collection_type_is(name, "System.Collections.Generic.Stack`1")) return COLLECTION_STACK;
    if (collection_type_is(name, "System.Collections.Generic.SortedDictionary`2")) return COLLECTION_SORTED_DICTIONARY;
    if (collection_type_is(name, "System.Collections.Generic.SortedList`2")) return COLLECTION_SORTED_LIST;
    if (collection_type_is(name, "System.Collections.Generic.SortedSet`1")) return COLLECTION_SORTED_SET;
    if (collection_type_is(name, "System.Collections.Generic.LinkedList`1")) return COLLECTION_LINKED_LIST;
    return COLLECTION_NONE;
}

static int collection_hashed(const bcl_collection *c)
{
    return c->kind == COLLECTION_DICTIONARY || c->kind == COLLECTION_SET;
}

static int collection_sorted(const bcl_collection *c)
{
    return c->kind == COLLECTION_SORTED_DICTIONARY || c->kind == COLLECTION_SORTED_LIST || c->kind == COLLECTION_SORTED_SET;
}

static int collection_map(const bcl_collection *c)
{
    return c->kind == COLLECTION_DICTIONARY || c->kind == COLLECTION_SORTED_DICTIONARY || c->kind == COLLECTION_SORTED_LIST;
}

static int collection_associative(const bcl_collection *c)
{
    return collection_hashed(c) || collection_sorted(c);
}

static void collection_free_storage(xxemul_dotnet_bcl_host *h, bcl_collection *c)
{
    host_free(h, c->items, c->capacity * sizeof(*c->items));
    if (!c->range_source) host_free(h, c->entries, c->capacity * sizeof(*c->entries));
    host_free(h, c->buckets, c->capacity * sizeof(*c->buckets));
}

static void bcl_collection_free(xxemul_dotnet_bcl_host *h, bcl_collection *c)
{
    collection_free_storage(h, c);
    host_free(h, c, sizeof(*c));
}

static uint32_t collection_item_index(const bcl_collection *c, uint32_t i)
{
    if (c->kind == COLLECTION_QUEUE) return (c->head + i) % c->capacity;
    if (c->kind == COLLECTION_STACK) return c->count - i - 1;
    return i;
}

/* The stored value decides, never the declared element type. */
static void collection_visit_value(xxemul_dotnet_value item, void (*visit)(void *, uint32_t), void *visitor)
{
    if (item.kind >= XXEMUL_DOTNET_VALUE_OBJECT && item.bits) visit(visitor, xxemul_dotnet_vm_value_reference(item));
}

static void bcl_collection_visit(const bcl_collection *c, void (*visit)(void *, uint32_t), void *visitor)
{
    uint32_t i;
    visit(visitor, c->comparer);
    if (c->range_source) {
        visit(visitor, c->range_source);
        visit(visitor, xxemul_dotnet_vm_value_reference(c->lower));
        visit(visitor, xxemul_dotnet_vm_value_reference(c->upper));
        return;
    }
    if (c->kind == COLLECTION_LINKED_LIST) {
        visit(visitor, c->head);
        visit(visitor, c->tail);
        return;
    }
    if (collection_associative(c)) {
        for (i = 0; i < c->used; ++i) {
            const bcl_collection_entry *entry = &c->entries[i];
            if (!entry->occupied) continue;
            collection_visit_value(entry->key, visit, visitor);
            collection_visit_value(entry->value, visit, visitor);
        }
    } else {
        for (i = 0; i < c->count; ++i) collection_visit_value(c->items[collection_item_index(c, i)], visit, visitor);
    }
}

static uint32_t collection_bucket(uint32_t hash, uint32_t capacity)
{
    /* Entry slots determine enumeration order independently of the buckets. */
    return ((hash ^ (hash >> 16)) * UINT32_C(0x9e3779b1)) & (capacity - 1);
}

static xxemul_status collection_resize(xxemul_dotnet_bcl_host *h, bcl_collection *c, uint32_t capacity)
{
    uint32_t i;
    if (capacity == c->capacity) return XXEMUL_STATUS_OK;
    if (collection_hashed(c)) {
        bcl_collection_entry *entries;
        uint32_t *buckets;
        size_t bytes, old_bytes = c->capacity * sizeof(*entries);
        if (capacity > SIZE_MAX / sizeof(*entries)) return XXEMUL_STATUS_LIMIT_REACHED;
        bytes = capacity * sizeof(*entries);
        buckets = host_alloc(h, capacity * sizeof(*buckets));
        if (!buckets) return XXEMUL_STATUS_LIMIT_REACHED;
        if (bytes > h->config.max_native_bytes - h->native_bytes + old_bytes) {
            host_free(h, buckets, capacity * sizeof(*buckets));
            return XXEMUL_STATUS_LIMIT_REACHED;
        }
        /* Grow the slot storage in place when possible. A full second slot
         * table would charge both generations of the same entries. */
        entries = realloc(c->entries, bytes);
        if (!entries) {
            host_free(h, buckets, capacity * sizeof(*buckets));
            return XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        h->native_bytes = h->native_bytes - old_bytes + bytes;
        for (i = 0; i < c->used; ++i) {
            uint32_t slot;
            if (!entries[i].occupied) continue;
            slot = collection_bucket(entries[i].hash, capacity);
            entries[i].next = buckets[slot];
            buckets[slot] = i + 1;
        }
        host_free(h, c->buckets, c->capacity * sizeof(*c->buckets));
        c->entries = entries;
        c->buckets = buckets;
    } else if (collection_sorted(c)) {
        bcl_collection_entry *entries = NULL;
        if (capacity > SIZE_MAX / sizeof(*entries)) return XXEMUL_STATUS_LIMIT_REACHED;
        if (capacity) {
            entries = host_alloc(h, capacity * sizeof(*entries));
            if (!entries) return XXEMUL_STATUS_LIMIT_REACHED;
            if (c->count) memcpy(entries, c->entries, c->count * sizeof(*entries));
        }
        host_free(h, c->entries, c->capacity * sizeof(*c->entries));
        c->entries = entries;
    } else {
        xxemul_dotnet_value *items = NULL;
        /* A collection's backing array is guest storage. Keep the existing
         * items and capacity intact if the replacement cannot be allocated. */
        if (capacity && (capacity > SIZE_MAX / sizeof(*items) || !(items = host_alloc(h, capacity * sizeof(*items)))))
            return c->vm ? xxemul_dotnet_vm_raise_type(c->vm, "System.OutOfMemoryException") : XXEMUL_STATUS_LIMIT_REACHED;
        if (c->kind == COLLECTION_QUEUE) {
            for (i = 0; i < c->count; ++i) items[i] = c->items[collection_item_index(c, i)];
            c->head = 0;
        } else if (c->count) memcpy(items, c->items, c->count * sizeof(*items));
        host_free(h, c->items, c->capacity * sizeof(*c->items));
        c->items = items;
    }
    c->capacity = capacity;
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_reserve(xxemul_dotnet_bcl_host *h, bcl_collection *c, uint32_t needed)
{
    uint32_t capacity = c->capacity ? c->capacity : 4;
    if (needed <= c->capacity) return XXEMUL_STATUS_OK;
    /* List<T> doubles once and then takes what is asked for; Capacity is visible. */
    if (c->kind == COLLECTION_LIST && c->capacity <= INT32_MAX / 2) {
        if (c->capacity) capacity *= 2;
        return collection_resize(h, c, capacity < needed ? needed : capacity);
    }
    while (capacity < needed) {
        if (capacity > INT32_MAX / 2) return XXEMUL_STATUS_LIMIT_REACHED;
        capacity *= 2;
    }
    return collection_resize(h, c, capacity);
}

static uint8_t collection_primitive(const xxemul_dotnet_type *type)
{
    uint8_t kind = type->element_type;
    return (kind >= 2 && kind <= 13) || kind == 24 || kind == 25 ? kind : 0;
}

static int collection_nullable(const xxemul_dotnet_type *type)
{
    return type->argument_count == 1 && type->element_type == 17 && collection_type_is(type->name, "System.Nullable`1");
}

static xxemul_status collection_nullable_read(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                              xxemul_dotnet_value input, xxemul_dotnet_value *item, int *present)
{
    xxemul_dotnet_value flag;
    xxemul_status status = xxemul_dotnet_vm_struct_field(vm, type, &input, &collection_bool, 0, 0, &flag);
    if (status != XXEMUL_STATUS_OK) return status;
    *present = flag.bits != 0;
    return *present ? xxemul_dotnet_vm_struct_field(vm, type, &input, type->arguments, 1, 0, item) : XXEMUL_STATUS_OK;
}

static xxemul_status collection_box(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value *item)
{
    uint32_t reference;
    xxemul_status status;
    if (item->kind == XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_OK;
    status = xxemul_dotnet_vm_box(vm, type->name, *item, &reference);
    if (status == XXEMUL_STATUS_OK) *item = object_value(reference);
    return status;
}

static xxemul_status guid_order(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, xxemul_dotnet_value right, int32_t *order);

static xxemul_status collection_struct_equal(xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value left,
                                             xxemul_dotnet_value right, int *equal);

static xxemul_status collection_equal(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                      xxemul_dotnet_value left, xxemul_dotnet_value right, int *equal)
{
    uint8_t primitive = collection_primitive(type);
    const char *ltext, *rtext;
    size_t lsize, rsize;
    int handled;
    xxemul_dotnet_value args[2], result;
    xxemul_status status;
    if (primitive) {
        *equal = primitive_compare(vm, primitive, left.bits, right.bits) == 0;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(type->name, "System.Decimal")) {
        int32_t order;
        status = bcl_decimal_order(vm, left, right, &order);
        if (status == XXEMUL_STATUS_OK) *equal = order == 0;
        return status;
    }
    if (collection_nullable(type)) {
        int a = 0, b = 0;
        status = collection_nullable_read(vm, type, left, &left, &a);
        if (status == XXEMUL_STATUS_OK) status = collection_nullable_read(vm, type, right, &right, &b);
        if (status != XXEMUL_STATUS_OK) return status;
        if (a && b) return collection_equal(vm, type->arguments, left, right, equal);
        *equal = a == b;
        return XXEMUL_STATUS_OK;
    }
    if ((left.kind == XXEMUL_DOTNET_VALUE_OBJECT && !left.bits) ||
        (right.kind == XXEMUL_DOTNET_VALUE_OBJECT && !right.bits)) {
        *equal = left.kind == right.kind && left.bits == right.bits;
        return XXEMUL_STATUS_OK;
    }
    ltext = get_string(vm, left, &lsize);
    if (ltext) {
        rtext = get_string(vm, right, &rsize);
        *equal = rtext && lsize == rsize && !memcmp(ltext, rtext, lsize);
        return XXEMUL_STATUS_OK;
    }
    status = bcl_tuple_equal(vm, type, left, right, equal, &handled);
    if (status != XXEMUL_STATUS_OK || handled) return status;
    status = xxemul_dotnet_vm_compare_guest(vm, type, left, right, 0, &result, &handled);
    if (status != XXEMUL_STATUS_OK) return status;
    if (handled) {
        *equal = !!result.bits;
        return XXEMUL_STATUS_OK;
    }
    status = collection_box(vm, type, &left);
    if (status == XXEMUL_STATUS_OK) status = collection_box(vm, type, &right);
    if (status != XXEMUL_STATUS_OK) return status;
    args[0] = left;
    args[1] = right;
    status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_EQUALS, args, 2, &result, &handled);
    if (status != XXEMUL_STATUS_OK) return status;
    if (handled) *equal = !!result.bits;
    else {
        xxemul_dotnet_value l, r;
        if (xxemul_dotnet_vm_unbox(vm, (uint32_t)left.bits, &l) == XXEMUL_STATUS_OK &&
            xxemul_dotnet_vm_unbox(vm, (uint32_t)right.bits, &r) == XXEMUL_STATUS_OK) {
            const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)left.bits);
            const xxemul_dotnet_class *enumeration = xxemul_dotnet_vm_enum_type(vm, (uint32_t)left.bits);
            if (!strcmp(name, "System.Decimal")) {
                int32_t order;
                if (strcmp(name, xxemul_dotnet_vm_object_type(vm, (uint32_t)right.bits))) {
                    *equal = 0;
                    return XXEMUL_STATUS_OK;
                }
                status = bcl_decimal_order(vm, left, right, &order);
                if (status == XXEMUL_STATUS_OK) *equal = order == 0;
                return status;
            }
            primitive = enumeration ? enumeration->enum_kind : xxemul_dotnet_primitive_type(name);
            if (!primitive) return collection_struct_equal(vm, name, left, right, equal);
            *equal = !strcmp(name, xxemul_dotnet_vm_object_type(vm, (uint32_t)right.bits)) &&
                     primitive_compare(vm, primitive, l.bits, r.bits) == 0;
        } else {
            const bcl_object *one = version_record(vm, left), *two = version_record(vm, right);
            *equal = left.bits == right.bits || (one && two ? !version_compare(one, two) : culture_same(vm, left, right));
        }
    }
    return XXEMUL_STATUS_OK;
}

/* ValueType.Equals includes private instance fields. Read the actual
 * fields so the comparison also works for default and nested values. */
static xxemul_status collection_struct_equal(xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value left,
                                             xxemul_dotnet_value right, int *equal)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *other = xxemul_dotnet_vm_object_type(vm, (uint32_t)right.bits);
    size_t i;
    *equal = 0;
    if (left.bits == right.bits) {
        *equal = 1;
        return XXEMUL_STATUS_OK;
    }
    if (!other || strcmp(name, other)) return XXEMUL_STATUS_OK;
    if (!strcmp(name, "System.Guid")) {
        int32_t order = 1;
        xxemul_status status = guid_order(vm, left, right, &order);
        *equal = !order;
        return status;
    }
    for (i = 0; i < program->type_def_count; ++i)
        if (!strcmp(program->types[i].name, name)) break;
    if (i == program->type_def_count || !program->types[i].is_value_type || program->types[i].is_generic)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    {
        uint32_t owner = program->types[i].token;
        for (i = 0; i < program->field_count; ++i) {
            const xxemul_dotnet_field *field = program->fields + i;
            xxemul_dotnet_value a, b;
            xxemul_dotnet_root root, second;
            xxemul_status status;
            int same = 0;
            if (field->owner_token != owner || (field->flags & 0x10)) continue;
            status = xxemul_dotnet_vm_read_field(vm, i, left, &a);
            if (status != XXEMUL_STATUS_OK) return status;
            xxemul_dotnet_vm_push_root(vm, &root, a);
            status = xxemul_dotnet_vm_read_field(vm, i, right, &b);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_dotnet_vm_push_root(vm, &second, b);
                status = collection_equal(vm, &field->type, a, b, &same);
                xxemul_dotnet_vm_pop_root(vm, &second);
            }
            xxemul_dotnet_vm_pop_root(vm, &root);
            if (status != XXEMUL_STATUS_OK || !same) return status;
        }
    }
    *equal = 1;
    return XXEMUL_STATUS_OK;
}

/* String.GetHashCode of the 32 and of the 64 bit .NET Framework. */
static xxemul_status string_hash(xxemul_dotnet_vm *vm, const char *text, size_t size, uint32_t *hash)
{
    utf16_reader reader = {(const unsigned char *)text, 0, size, 0};
    int narrow = xxemul_dotnet_vm_pointer_size(vm) == 4, step;
    uint32_t one = narrow ? (UINT32_C(5381) << 16) + 5381 : 5381, two = one, pair = 0, *turn = &one;
    uint16_t unit;
    size_t i;
    for (i = 0; (step = utf16_next(&reader, &unit)) > 0; ++i) {
        if (!narrow) {
            if (!unit) break;
            *turn = ((*turn << 5) + *turn) ^ unit;
            turn = turn == &one ? &two : &one;
            continue;
        }
        if (!(i & 1)) {
            pair = unit;
            continue;
        }
        pair |= (uint32_t)unit << 16;
        *turn = ((*turn << 5) + *turn + (uint32_t)((int32_t)*turn >> 27)) ^ pair;
        turn = turn == &one ? &two : &one;
        pair = 0;
    }
    if (step < 0) return XXEMUL_STATUS_DECODE_ERROR;
    if (narrow) {
        if (i & 1) {
            *turn = ((*turn << 5) + *turn + (uint32_t)((int32_t)*turn >> 27)) ^ pair;
            turn = turn == &one ? &two : &one;
        }
        /* With three characters or more left the loop takes two pairs. */
        if (turn == &two && (i & 3) == 3) two = ((two << 5) + two + (uint32_t)((int32_t)two >> 27)) ^ 0;
    }
    *hash = one + two * UINT32_C(1566083941);
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_clock_hash(xxemul_dotnet_vm *vm, const char *type_name, xxemul_dotnet_value item, uint32_t *hash, int *handled);

static xxemul_status collection_hash(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     xxemul_dotnet_value item, int for_table, uint32_t *hash);

/* ValueType.GetHashCode: equal structures have equal codes. The numbers differ from
 * .NET Framework, where they depend on the types that the process used before. */
static xxemul_status collection_struct_hash(xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value item, uint32_t *hash)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    uint32_t owner;
    size_t i;
    for (i = 0; i < program->type_def_count; ++i)
        if (!strcmp(program->types[i].name, name)) break;
    if (i == program->type_def_count || !program->types[i].is_value_type || program->types[i].is_generic)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    owner = program->types[i].token;
    for (*hash = 5381; *name; ++name) *hash = *hash * 33u ^ (uint8_t)*name;
    for (i = 0; i < program->field_count; ++i) {
        const xxemul_dotnet_field *field = program->fields + i;
        xxemul_dotnet_value member;
        xxemul_dotnet_root root;
        uint32_t part;
        xxemul_status status;
        if (field->owner_token != owner || (field->flags & 0x10)) continue;
        status = xxemul_dotnet_vm_read_field(vm, i, item, &member);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, member);
        status = collection_hash(vm, &field->type, member, 0, &part);
        xxemul_dotnet_vm_pop_root(vm, &root);
        if (status != XXEMUL_STATUS_OK) return status;
        *hash = *hash * 33u ^ part;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_hash(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     xxemul_dotnet_value item, int for_table, uint32_t *hash)
{
    uint8_t primitive = collection_primitive(type);
    const char *text;
    size_t bytes, i;
    xxemul_dotnet_value result;
    xxemul_status status;
    int handled;
    if (primitive) {
        *hash = primitive_hash(primitive, item.bits);
        return XXEMUL_STATUS_OK;
    }
    if (for_table && !strcmp(type->name, "System.Decimal")) return bcl_decimal_table_hash(vm, item, hash);
    if (collection_nullable(type)) {
        int present;
        status = collection_nullable_read(vm, type, item, &item, &present);
        if (status != XXEMUL_STATUS_OK) return status;
        if (present) return collection_hash(vm, type->arguments, item, for_table, hash);
        *hash = 0;
        return XXEMUL_STATUS_OK;
    }
    status = bcl_clock_hash(vm, type->name, item, hash, &handled);
    if (status != XXEMUL_STATUS_OK || handled) return status;
    status = bcl_tuple_hash(vm, type, item, for_table, hash, &handled);
    if (status != XXEMUL_STATUS_OK || handled) return status;
    status = collection_box(vm, type, &item);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!item.bits) {
        *hash = 0;
        return XXEMUL_STATUS_OK;
    }
    text = get_string(vm, item, &bytes);
    if (text) {
        uint32_t bits = UINT32_C(2166136261);
        if (!for_table) return string_hash(vm, text, bytes, hash);
        for (i = 0; i < bytes; ++i) bits = (bits ^ (uint8_t)text[i]) * UINT32_C(16777619);
        *hash = bits;
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_HASHCODE, &item, 1, &result, &handled);
    if (status != XXEMUL_STATUS_OK) return status;
    if (handled) *hash = (uint32_t)result.bits;
    else if (xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, &result) == XXEMUL_STATUS_OK) {
        const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits);
        const xxemul_dotnet_class *enumeration = xxemul_dotnet_vm_enum_type(vm, (uint32_t)item.bits);
        if (for_table && !strcmp(name, "System.Decimal")) return bcl_decimal_table_hash(vm, item, hash);
        primitive = enumeration ? enumeration->enum_kind : xxemul_dotnet_primitive_type(name);
        if (!primitive && !strcmp(name, "System.Guid")) return guid_hash(vm, item, hash);
        if (!primitive) {
            status = bcl_clock_hash(vm, name, item, hash, &handled);
            if (status != XXEMUL_STATUS_OK || handled) return status;
        }
        if (!primitive) return collection_struct_hash(vm, name, item, hash);
        *hash = primitive_hash(primitive, result.bits);
    } else {
        const bcl_object *version = version_record(vm, item);
        *hash = version ? version_hash(version) : (uint32_t)item.bits;
    }
    return XXEMUL_STATUS_OK;
}

/* Ordinal comparison without case, and the keys of tables that use it. */
static uint16_t collection_upper(uint16_t ch)
{
    return unicode_upper(ch, LETTERS_INVARIANT);
}

static xxemul_status collection_ordinal_order(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, unsigned mode,
                                              xxemul_dotnet_value left, xxemul_dotnet_value right, int32_t *order)
{
    utf16_reader a = {0}, b = {0};
    int l, r;
    uint16_t x, y;
    if (!left.bits || !right.bits) {
        *order = (left.bits != 0) - (right.bits != 0);
        return XXEMUL_STATUS_OK;
    }
    a.text = (const unsigned char *)get_string(vm, left, &a.size);
    b.text = (const unsigned char *)get_string(vm, right, &b.size);
    if (!a.text || !b.text)
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ordinal StringComparer requires System.String arguments");
    for (;;) {
        l = utf16_next(&a, &x);
        r = utf16_next(&b, &y);
        if (l < 0 || r < 0) return XXEMUL_STATUS_DECODE_ERROR;
        if (!l || !r) {
            *order = l - r;
            return XXEMUL_STATUS_OK;
        }
        if (mode == COLLECTION_ORDINAL_IGNORE_CASE) {
            x = collection_upper(x);
            y = collection_upper(y);
        }
        if (x != y) {
            *order = (int32_t)x - (int32_t)y;
            return XXEMUL_STATUS_OK;
        }
    }
}

static xxemul_status collection_custom_compare(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                                const xxemul_dotnet_type *type, uint32_t comparer, const char *method,
                                                const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result)
{
    int handled;
    xxemul_status status = xxemul_dotnet_vm_comparer_guest(vm, type, comparer, method, arguments, count, result, &handled);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!handled) {
        const char *name = xxemul_dotnet_vm_object_type(vm, comparer);
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported comparer method: %s.%s for %s",
                         name ? name : "<unknown>", method, type->name);
    }
    return result->kind == XXEMUL_DOTNET_VALUE_I4 ? XXEMUL_STATUS_OK : XXEMUL_STATUS_DECODE_ERROR;
}

static xxemul_status collection_value_equal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                             const xxemul_dotnet_type *type, uint32_t comparer,
                                             xxemul_dotnet_value left, xxemul_dotnet_value right, int *equal)
{
    bcl_object *record = comparer ? lookup(h, vm, comparer) : NULL;
    if (!comparer || (record && record->kind == BCL_COMPARER && !record->codec))
        return collection_equal(vm, type, left, right, equal);
    if (record && record->kind == BCL_COMPARER) {
        int32_t order;
        xxemul_status status = collection_ordinal_order(h, vm, record->codec, left, right, &order);
        if (status == XXEMUL_STATUS_OK) *equal = order == 0;
        return status;
    } else {
        xxemul_dotnet_value arguments[] = {left, right}, result;
        xxemul_status status = collection_custom_compare(h, vm, type, comparer, "Equals", arguments, 2, &result);
        if (status == XXEMUL_STATUS_OK) *equal = result.bits != 0;
        return status;
    }
}

static xxemul_status collection_value_hash(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                            const xxemul_dotnet_type *type, uint32_t comparer,
                                            xxemul_dotnet_value item, int for_table, uint32_t *hash)
{
    bcl_object *record = comparer ? lookup(h, vm, comparer) : NULL;
    if (!comparer || (record && record->kind == BCL_COMPARER && !record->codec))
        return collection_hash(vm, type, item, for_table, hash);
    if (for_table && item.kind == XXEMUL_DOTNET_VALUE_OBJECT && !item.bits) {
        *hash = 0;
        return XXEMUL_STATUS_OK;
    }
    if (record && record->kind == BCL_COMPARER) {
        utf16_reader reader = {0};
        uint32_t bits = UINT32_C(2166136261);
        uint16_t unit;
        int step;
        if (!item.bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        reader.text = (const unsigned char *)get_string(vm, item, &reader.size);
        if (!reader.text)
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ordinal StringComparer requires System.String arguments");
        if (!for_table) {
            if (record->codec != COLLECTION_ORDINAL_IGNORE_CASE)
                return string_hash(vm, (const char *)reader.text, reader.size, hash);
            /* Framework's exposed case-insensitive hash stops at a zero
             * code unit. The table hash below consumes the whole key. */
            bits = 5381;
            while ((step = utf16_next(&reader, &unit)) > 0 && unit) bits = (bits * 33u) ^ collection_upper(unit);
            if (step < 0) return XXEMUL_STATUS_DECODE_ERROR;
            *hash = bits;
            return XXEMUL_STATUS_OK;
        }
        while ((step = utf16_next(&reader, &unit)) > 0) {
            if (record->codec == COLLECTION_ORDINAL_IGNORE_CASE) {
                unit = collection_upper(unit);
            }
            bits = (bits ^ unit) * UINT32_C(16777619);
        }
        if (step < 0) return XXEMUL_STATUS_DECODE_ERROR;
        *hash = bits;
        return XXEMUL_STATUS_OK;
    } else {
        xxemul_dotnet_value result;
        xxemul_status status = collection_custom_compare(h, vm, type, comparer, "GetHashCode", &item, 1, &result);
        if (status == XXEMUL_STATUS_OK) *hash = (uint32_t)result.bits;
        return status;
    }
}

static xxemul_status collection_check_key(xxemul_dotnet_vm *vm, const bcl_collection *c, xxemul_dotnet_value key)
{
    if (collection_map(c)) {
        if (key.kind == XXEMUL_DOTNET_VALUE_OBJECT && !key.bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "key");
        if (collection_nullable(c->type->arguments)) {
            xxemul_dotnet_value item;
            int present;
            xxemul_status status = collection_nullable_read(vm, c->type->arguments, key, &item, &present);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!present)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "key");
        }
    }
    return XXEMUL_STATUS_OK;
}

/* Find the link to an entry, so unlinking it never needs a second search. */
static xxemul_status collection_find_key(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, xxemul_dotnet_value key,
                                          uint32_t *hash, uint32_t **link)
{
    uint32_t version, restarts = 0;
    xxemul_status status;
    *link = NULL;
    status = collection_check_key(vm, c, key);
    if (status != XXEMUL_STATUS_OK) return status;
    status = collection_value_hash(h, vm, c->type->arguments, c->comparer, key, 1, hash);
    if (status != XXEMUL_STATUS_OK) return status;
    /* A guest comparer can change this collection. Every pointer into its
     * storage is then stale, so search the new table from its bucket. */
restart:
    version = c->version;
    *link = NULL;
    if (!c->capacity) return XXEMUL_STATUS_OK;
    *link = &c->buckets[collection_bucket(*hash, c->capacity)];
    while (**link) {
        bcl_collection_entry *entry = &c->entries[**link - 1];
        if (entry->hash == *hash) {
            int equal;
            status = collection_value_equal(h, vm, c->type->arguments, c->comparer, entry->key, key, &equal);
            if (status != XXEMUL_STATUS_OK) return status;
            if (c->version != version) {
                if (++restarts > COLLECTION_RESTARTS) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
                goto restart;
            }
            if (equal) return XXEMUL_STATUS_OK;
        }
        *link = &entry->next;
    }
    return XXEMUL_STATUS_OK;
}

/* The key stays rooted between the guest's GetHashCode and Equals. */
static xxemul_status collection_find(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, xxemul_dotnet_value key,
                                      uint32_t *hash, uint32_t **link)
{
    bcl_root root = {.values = {&key}};
    xxemul_status status;
    host_root(h, vm, &root);
    status = collection_find_key(h, vm, c, key, hash, link);
    host_unroot(h, &root);
    return status;
}

static xxemul_status collection_insert(xxemul_dotnet_bcl_host *h, bcl_collection *c, uint32_t hash,
                                        xxemul_dotnet_value key, xxemul_dotnet_value item)
{
    bcl_collection_entry *entry;
    uint32_t slot, bucket;
    xxemul_status status = collection_reserve(h, c, c->count + 1);
    if (status != XXEMUL_STATUS_OK) return status;
    if (c->free_slot) {
        slot = c->free_slot - 1;
        c->free_slot = c->entries[slot].next;
    } else slot = c->used++;
    bucket = collection_bucket(hash, c->capacity);
    entry = &c->entries[slot];
    *entry = (bcl_collection_entry){key, item, hash, c->buckets[bucket], 1};
    c->buckets[bucket] = slot + 1;
    ++c->count;
    ++c->version;
    return XXEMUL_STATUS_OK;
}

static void collection_remove(bcl_collection *c, uint32_t *link)
{
    uint32_t previous = *link;
    bcl_collection_entry *entry = &c->entries[previous - 1];
    *link = entry->next;
    entry->occupied = 0;
    entry->next = c->free_slot;
    c->free_slot = previous;
    --c->count;
    ++c->version;
    /* As HashSet<T> in the CLR: an emptied set fills from its first slot again. */
    if (c->kind == COLLECTION_SET && !c->count) c->used = c->free_slot = 0;
}

static xxemul_status collection_append(xxemul_dotnet_bcl_host *h, bcl_collection *c, xxemul_dotnet_value item)
{
    uint32_t index;
    xxemul_status status = collection_reserve(h, c, c->count + 1);
    if (status != XXEMUL_STATUS_OK) return status;
    index = c->kind == COLLECTION_QUEUE ? (c->head + c->count) % c->capacity : c->count;
    c->items[index] = item;
    ++c->count;
    ++c->version;
    return XXEMUL_STATUS_OK;
}

static bcl_object *collection_linked_node(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference)
{
    bcl_object *node = reference ? lookup(h, vm, reference) : NULL;
    return node && node->kind == BCL_LINKED_NODE ? node : NULL;
}

static xxemul_status collection_linked_new(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                            xxemul_dotnet_value item, bcl_object **node)
{
    const xxemul_dotnet_type *type;
    xxemul_status status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.LinkedListNode`1", 18,
                                                          c->type->arguments, 1, &type);
    if (status != XXEMUL_STATUS_OK) return status;
    status = new_host_object(h, vm, type->name, BCL_LINKED_NODE, node);
    if (status == XXEMUL_STATUS_OK) (*node)->target = item;
    return status;
}

static void collection_linked_insert(bcl_collection *c, bcl_object *node, bcl_object *before, bcl_object *after)
{
    node->source = c->owner;
    node->index = before ? before->reference : 0;
    node->position = after ? after->reference : 0;
    if (before) before->position = node->reference;
    else c->head = node->reference;
    if (after) after->index = node->reference;
    else c->tail = node->reference;
    ++c->count;
    ++c->version;
}

static void collection_linked_remove(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, bcl_object *node)
{
    bcl_object *before = collection_linked_node(h, vm, (uint32_t)node->index);
    bcl_object *after = collection_linked_node(h, vm, (uint32_t)node->position);
    if (before) before->position = node->position;
    else c->head = (uint32_t)node->position;
    if (after) after->index = node->index;
    else c->tail = (uint32_t)node->index;
    node->source = 0;
    node->index = 0;
    node->position = 0;
    --c->count;
    ++c->version;
}

static xxemul_status collection_linked_find(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                             xxemul_dotnet_value item, int reverse, bcl_object **found)
{
    uint32_t reference = reverse ? c->tail : c->head, version = c->version;
    *found = NULL;
    while (reference) {
        bcl_object *node = collection_linked_node(h, vm, reference);
        xxemul_status status;
        int equal;
        if (!node) return XXEMUL_STATUS_INVALID_IMAGE;
        status = collection_equal(vm, c->type->arguments, node->target, item, &equal);
        if (status != XXEMUL_STATUS_OK) return status;
        if (version != c->version) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        if (equal) {
            *found = node;
            break;
        }
        reference = (uint32_t)(reverse ? node->index : node->position);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_linked_node_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *node,
                                                  const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                                  size_t count, xxemul_dotnet_value *result)
{
    const char *name = m->name;
    if (count == 2 && !strcmp(name, ".ctor")) {
        if (node) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        node = attach(h, vm, (uint32_t)a[0].bits, BCL_LINKED_NODE);
        if (!node) return XXEMUL_STATUS_LIMIT_REACHED;
        node->target = a[1];
        return XXEMUL_STATUS_OK;
    }
    if (!node || node->kind != BCL_LINKED_NODE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 1) {
        if (!strcmp(name, "get_List")) *result = object_value(node->source);
        else if (!strcmp(name, "get_Next")) *result = object_value((uint32_t)node->position);
        else if (!strcmp(name, "get_Previous")) *result = object_value((uint32_t)node->index);
        else if (!strcmp(name, "get_Value")) *result = node->target;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "set_Value")) {
        node->target = a[1];
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_linked_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                             const char *name, const char *return_name, const xxemul_dotnet_value *a,
                                             size_t count, xxemul_dotnet_value *result)
{
    int void_result = !strcmp(return_name, "System.Void"), first = !strcmp(name, "AddFirst"), last = !strcmp(name, "AddLast");
    int before = !strcmp(name, "AddBefore"), after = !strcmp(name, "AddAfter");
    bcl_object *node;
    if (count == 1) {
        uint32_t reference;
        if (!strcmp(name, "get_First") || !strcmp(name, "get_Last")) {
            *result = object_value(!strcmp(name, "get_First") ? c->head : c->tail);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "Clear")) {
            while ((node = collection_linked_node(h, vm, c->head)) != NULL) collection_linked_remove(h, vm, c, node);
            ++c->version;
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "RemoveFirst") || !strcmp(name, "RemoveLast")) {
            reference = !strcmp(name, "RemoveFirst") ? c->head : c->tail;
            node = collection_linked_node(h, vm, reference);
            if (!node) return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "The LinkedList is empty.", NULL);
            collection_linked_remove(h, vm, c, node);
            return XXEMUL_STATUS_OK;
        }
    }
    if (((first || last || !strcmp(name, "Add")) && count == 2) || ((before || after) && count == 3)) {
        bcl_object *previous = NULL, *next = NULL;
        if (before || after) {
            bcl_object *anchor = collection_linked_node(h, vm, (uint32_t)a[1].bits);
            if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "node");
            if (!anchor || anchor->source != c->owner) return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "The LinkedList node does not belong to current LinkedList.", NULL);
            previous = before ? collection_linked_node(h, vm, (uint32_t)anchor->index) : anchor;
            next = after ? collection_linked_node(h, vm, (uint32_t)anchor->position) : anchor;
        } else if (first) next = collection_linked_node(h, vm, c->head);
        else previous = collection_linked_node(h, vm, c->tail);
        if (void_result && strcmp(name, "Add")) {
            if (!a[count - 1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, before || after ? "newNode" : "node");
            node = collection_linked_node(h, vm, (uint32_t)a[count - 1].bits);
            if (!node || node->source) return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "The LinkedList node already belongs to a LinkedList.", NULL);
        } else {
            xxemul_status status = collection_linked_new(h, vm, c, a[count - 1], &node);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        collection_linked_insert(c, node, previous, next);
        if (!void_result) *result = object_value(node->reference);
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && (!strcmp(name, "Find") || !strcmp(name, "FindLast") || !strcmp(name, "Contains") || !strcmp(name, "Remove"))) {
        int remove = !strcmp(name, "Remove");
        if (remove && void_result) {
            if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "node");
            node = collection_linked_node(h, vm, (uint32_t)a[1].bits);
            if (!node || node->source != c->owner) return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "The LinkedList node does not belong to current LinkedList.", NULL);
        } else {
            xxemul_status status = collection_linked_find(h, vm, c, a[1], !strcmp(name, "FindLast"), &node);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (remove && node) collection_linked_remove(h, vm, c, node);
        if (!void_result) {
            if (remove || !strcmp(name, "Contains")) *result = value(XXEMUL_DOTNET_VALUE_I4, node != NULL);
            else *result = object_value(node ? node->reference : 0);
        }
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_compare(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                        xxemul_dotnet_value a, xxemul_dotnet_value b, int32_t *order)
{
    uint8_t primitive = collection_primitive(type);
    xxemul_dotnet_value result;
    xxemul_status status;
    int handled;
    if (primitive) {
        *order = primitive_compare(vm, primitive, a.bits, b.bits);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(type->name, "System.DateTime") || !strcmp(type->name, "System.TimeSpan"))
        return bcl_clock_order(vm, type, a, b, order);
    if (!strcmp(type->name, "System.Decimal")) return bcl_decimal_order(vm, a, b, order);
#ifdef _WIN32
    if (!strcmp(type->name, "System.String")) {
        xxemul_dotnet_bcl_host *h = xxemul_dotnet_vm_bcl_context(vm);
        if (h) return bcl_linguistic_compare(h, vm, a, b, order);
    }
#endif
    if (collection_nullable(type)) {
        int left = 0, right = 0;
        status = collection_nullable_read(vm, type, a, &a, &left);
        if (status == XXEMUL_STATUS_OK) status = collection_nullable_read(vm, type, b, &b, &right);
        if (status != XXEMUL_STATUS_OK) return status;
        if (left && right) return collection_compare(vm, type->arguments, a, b, order);
        *order = left - right;
        return XXEMUL_STATUS_OK;
    }
    if ((a.kind == XXEMUL_DOTNET_VALUE_OBJECT && !a.bits) ||
        (b.kind == XXEMUL_DOTNET_VALUE_OBJECT && !b.bits)) {
        *order = (a.kind != XXEMUL_DOTNET_VALUE_OBJECT || a.bits) - (b.kind != XXEMUL_DOTNET_VALUE_OBJECT || b.bits);
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_compare_guest(vm, type, a, b, 1, &result, &handled);
    if (status != XXEMUL_STATUS_OK) return status;
    if (handled) {
        *order = (int32_t)result.bits;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(type->name, "System.Guid")) return guid_order(vm, a, b, order);
    if (a.kind != XXEMUL_DOTNET_VALUE_OBJECT || b.kind != XXEMUL_DOTNET_VALUE_OBJECT)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (version_record(vm, a) && version_record(vm, b)) {
        *order = version_compare(version_record(vm, a), version_record(vm, b));
        return XXEMUL_STATUS_OK;
    }
    return xxemul_dotnet_vm_compare_boxed(vm, (uint32_t)a.bits, (uint32_t)b.bits, order);
}

static xxemul_status collection_order_by(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                          uint32_t comparer, xxemul_dotnet_value left, xxemul_dotnet_value right, int32_t *order)
{
    bcl_object *record = comparer ? lookup(h, vm, comparer) : NULL;
    xxemul_dotnet_value arguments[] = {left, right}, result;
    xxemul_status status;
    if (!comparer || (record && record->kind == BCL_COMPARER && !record->codec))
        return collection_compare(vm, type, left, right, order);
    if (record && record->kind == BCL_COMPARER && record->codec == COLLECTION_COMPARISON) {
        status = xxemul_dotnet_vm_invoke_delegate(vm, record->source, arguments, 2, &result);
        if (status == XXEMUL_STATUS_OK) *order = (int32_t)result.bits;
        return status;
    }
    if (record && record->kind == BCL_COMPARER)
        return collection_ordinal_order(h, vm, record->codec, left, right, order);
    status = collection_custom_compare(h, vm, type, comparer, "Compare", arguments, 2, &result);
    if (status == XXEMUL_STATUS_OK) *order = (int32_t)result.bits;
    return status;
}

static bcl_collection *collection_range_owner(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_collection *c);

static xxemul_status collection_sorted_find_key(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_collection *c,
                                                 xxemul_dotnet_value key, uint32_t *index, int *found)
{
    uint32_t low, high, version, restarts = 0;
restart:
    low = 0;
    high = c->count;
    version = c->version;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        int32_t order;
        xxemul_status status = collection_order_by(h, vm, c->type->arguments, c->comparer,
                                                    key, c->entries[middle].key, &order);
        if (status != XXEMUL_STATUS_OK) return status;
        if (c->range_source) {
            /* A range borrows its owner's storage: a changed owner has moved it. */
            const bcl_collection *owner = collection_range_owner(h, vm, c);
            if (!owner || owner->version != version) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        }
        if (version != c->version) {
            if (++restarts > COLLECTION_RESTARTS) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
            goto restart;
        }
        if (!order) {
            *index = middle;
            *found = 1;
            return XXEMUL_STATUS_OK;
        }
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    *index = low;
    *found = 0;
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_sorted_find(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_collection *c,
                                             xxemul_dotnet_value key, uint32_t *index, int *found)
{
    bcl_root root = {.values = {&key}};
    xxemul_status status;
    host_root(h, vm, &root);
    status = collection_sorted_find_key(h, vm, c, key, index, found);
    host_unroot(h, &root);
    return status;
}

static xxemul_status collection_sorted_insert(xxemul_dotnet_bcl_host *h, bcl_collection *c, uint32_t index,
                                               xxemul_dotnet_value key, xxemul_dotnet_value item)
{
    xxemul_status status = collection_reserve(h, c, c->count + 1);
    if (status != XXEMUL_STATUS_OK) return status;
    memmove(c->entries + index + 1, c->entries + index, (c->count - index) * sizeof(*c->entries));
    c->entries[index] = (bcl_collection_entry){key, item, 0, 0, 1};
    c->used = ++c->count;
    if (c->count > c->room) c->room = c->room * 2 > c->count ? c->room * 2 : c->count > 4 ? c->count : 4;
    ++c->version;
    return XXEMUL_STATUS_OK;
}

static void collection_sorted_remove(bcl_collection *c, uint32_t index)
{
    c->used = --c->count;
    memmove(c->entries + index, c->entries + index + 1, (c->count - index) * sizeof(*c->entries));
    ++c->version;
}

static bcl_collection *collection_range_owner(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_collection *c)
{
    bcl_object *source = lookup(h, vm, c->range_source);
    return source ? source->collection : NULL;
}

static xxemul_status collection_range_update(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c)
{
    bcl_collection *owner;
    uint32_t start, end = 0;
    int found;
    xxemul_status status;
    if (!c->range_source) return XXEMUL_STATUS_OK;
    owner = collection_range_owner(h, vm, c);
    if (!owner) return XXEMUL_STATUS_INVALID_IMAGE;
    if (c->version == owner->version) return XXEMUL_STATUS_OK;
    status = collection_sorted_find(h, vm, owner, c->lower, &start, &found);
    if (status == XXEMUL_STATUS_OK) status = collection_sorted_find(h, vm, owner, c->upper, &end, &found);
    if (status != XXEMUL_STATUS_OK) return status;
    end += found ? 1u : 0u;
    if (end < start) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    c->entries = owner->entries ? owner->entries + start : NULL;
    c->used = c->count = end - start;
    c->version = owner->version;
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_range_contains(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_collection *c,
                                                xxemul_dotnet_value key, int *within)
{
    bcl_collection *owner = collection_range_owner(h, vm, c);
    int32_t low, high = 0;
    xxemul_status status;
    if (!owner) return XXEMUL_STATUS_INVALID_IMAGE;
    /* Only the bounds are compared: no entry storage is held here. */
    status = collection_order_by(h, vm, c->type->arguments, c->comparer, key, c->lower, &low);
    if (status == XXEMUL_STATUS_OK)
        status = collection_order_by(h, vm, c->type->arguments, c->comparer, key, c->upper, &high);
    if (status != XXEMUL_STATUS_OK) return status;
    *within = low >= 0 && high <= 0;
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_range_create(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                              xxemul_dotnet_value lower, xxemul_dotnet_value upper,
                                              xxemul_dotnet_value *result)
{
    bcl_object *record;
    bcl_collection *range;
    int32_t order;
    xxemul_status status;
    if (c->range_source) {
        /* A view checks its own bounds before the order of the new ones. */
        status = collection_order_by(h, vm, c->type->arguments, c->comparer, c->lower, lower, &order);
        if (status != XXEMUL_STATUS_OK) return status;
        if (order > 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        status = collection_order_by(h, vm, c->type->arguments, c->comparer, c->upper, upper, &order);
        if (status != XXEMUL_STATUS_OK) return status;
        if (order < 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    }
    status = collection_order_by(h, vm, c->type->arguments, c->comparer, lower, upper, &order);
    if (status != XXEMUL_STATUS_OK) return status;
    if (order > 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    status = new_host_object(h, vm, c->type->name, BCL_COLLECTION, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    range = host_alloc(h, sizeof(*range));
    if (!range) return XXEMUL_STATUS_LIMIT_REACHED;
    range->kind = c->kind;
    range->type = c->type;
    range->comparer = c->comparer;
    range->owner = record->reference;
    range->range_source = c->range_source ? c->range_source : c->owner;
    range->version = c->version - 1;
    range->lower = lower;
    range->upper = upper;
    record->collection = range;
    *result = object_value(record->reference);
    return collection_range_update(h, vm, range);
}

static xxemul_status bcl_keyvalue_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     xxemul_dotnet_value receiver, char **text, size_t *size)
{
    bcl_object buffer = {0};
    xxemul_status status = format_append(h, &buffer, "[", 1, 0, 0);
    unsigned i;
    for (i = 0; i < 2 && status == XXEMUL_STATUS_OK; ++i) {
        xxemul_dotnet_value item;
        const xxemul_dotnet_type *field = type->arguments + i;
        char *part = NULL;
        size_t length = 0;
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, field, i, 0, &item);
        if (status == XXEMUL_STATUS_OK) status = collection_box(vm, field, &item);
        if (status == XXEMUL_STATUS_OK) status = stringify(h, vm, item, &part, &length);
        if (status != XXEMUL_STATUS_OK) break;
        status = format_append(h, &buffer, part, length, 0, 0);
        host_free(h, part, length + 1);
        if (status == XXEMUL_STATUS_OK) status = format_append(h, &buffer, i ? "]" : ", ", i ? 1 : 2, 0, 0);
    }
    if (status == XXEMUL_STATUS_OK) {
        *size = buffer.length;
        *text = host_string(h, (const char *)buffer.bytes, *size);
        if (!*text) status = XXEMUL_STATUS_LIMIT_REACHED;
    }
    host_free(h, buffer.bytes, buffer.capacity);
    return status;
}

static xxemul_status collection_struct_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                           const char *name, const xxemul_dotnet_value *a, size_t count,
                                           xxemul_dotnet_value *result)
{
    xxemul_dotnet_value receiver, field;
    xxemul_status status;
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    receiver = a[0];
    if (type->argument_count == 2) {
        if (count == 3 && !strcmp(name, ".ctor")) {
            field = a[1];
            status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments, 0, 1, &field);
            if (status != XXEMUL_STATUS_OK) return status;
            field = a[2];
            return xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments + 1, 1, 1, &field);
        }
        if (count == 1 && !strcmp(name, "get_Key")) return xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments, 0, 0, result);
        if (count == 1 && !strcmp(name, "get_Value")) return xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments + 1, 1, 0, result);
        if (count == 1 && !strcmp(name, "ToString")) {
            char *text;
            size_t length;
            status = bcl_keyvalue_text(h, vm, type, receiver, &text, &length);
            if (status != XXEMUL_STATUS_OK) return status;
            status = text_result(vm, text, length, result);
            host_free(h, text, length + 1);
            return status;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (count == 2 && !strcmp(name, ".ctor")) {
        field = a[1];
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments, 1, 1, &field);
        if (status != XXEMUL_STATUS_OK) return status;
        field = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_bool, 0, 1, &field);
    }
    status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_bool, 0, 0, &field);
    if (status != XXEMUL_STATUS_OK) return status;
    if (count == 1 && !strcmp(name, "get_HasValue")) {
        *result = field;
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "get_Value")) {
        if (!field.bits) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        return xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments, 1, 0, result);
    }
    if (count == 1 && !strcmp(name, "ToString")) {
        char *text = NULL;
        size_t length = 0;
        if (!field.bits) return text_result(vm, "", 0, result);
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments, 1, 0, &field);
        if (status == XXEMUL_STATUS_OK) status = collection_box(vm, type->arguments, &field);
        if (status == XXEMUL_STATUS_OK) status = stringify(h, vm, field, &text, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, length, result);
        host_free(h, text, length + 1);
        return status;
    }
    if ((count == 1 || count == 2) && !strcmp(name, "GetValueOrDefault")) {
        if (count == 2 && !field.bits) {
            *result = a[1];
            return XXEMUL_STATUS_OK;
        }
        return xxemul_dotnet_vm_struct_field(vm, type, &receiver, type->arguments, 1, 0, result);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_element_type(xxemul_dotnet_vm *vm, bcl_collection *c, unsigned view,
                                              const xxemul_dotnet_type **element)
{
    if (collection_map(c) && !view) {
        if (!c->pair_type) {
            xxemul_status status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.KeyValuePair`2", 17,
                                                                   c->type->arguments, 2, &c->pair_type);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        *element = c->pair_type;
    } else *element = c->type->arguments + (view == COLLECTION_VALUES);
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_pair(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     const bcl_collection_entry *entry, xxemul_dotnet_value *result)
{
    xxemul_dotnet_value key = entry->key, item = entry->value;
    xxemul_status status;
    *result = xxemul_dotnet_vm_default_value(vm, type);
    status = xxemul_dotnet_vm_struct_field(vm, type, result, type->arguments, 0, 1, &key);
    if (status != XXEMUL_STATUS_OK) return status;
    return xxemul_dotnet_vm_struct_field(vm, type, result, type->arguments + 1, 1, 1, &item);
}

/* The next slot is independent of the number of live hash entries. Scanning
 * occupied slots preserves Framework order after removing and adding keys. */
static xxemul_status collection_next(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_collection *c, unsigned view,
                                     const xxemul_dotnet_type *element, uint32_t *next, xxemul_dotnet_value *item)
{
    if (c->kind == COLLECTION_LINKED_LIST) {
        uint32_t reference = *next ? *next : c->head;
        if (reference && reference < UINT32_MAX - 1) {
            bcl_object *node = collection_linked_node(h, vm, reference);
            if (!node || node->source != c->owner) return XXEMUL_STATUS_INVALID_IMAGE;
            *item = node->target;
            *next = node->position ? (uint32_t)node->position : UINT32_MAX - 1;
            return XXEMUL_STATUS_OK;
        }
        *next = UINT32_MAX;
        *item = xxemul_dotnet_vm_default_value(vm, element);
        return XXEMUL_STATUS_OK;
    }
    while (*next < (collection_associative(c) ? c->used : c->count)) {
        uint32_t i = (*next)++;
        if (view == COLLECTION_REVERSED) i = c->count - 1 - i;
        if (!collection_associative(c)) {
            *item = c->items[collection_item_index(c, i)];
            return XXEMUL_STATUS_OK;
        }
        if (!c->entries[i].occupied) continue;
        if (collection_map(c) && !view) return collection_pair(vm, element, &c->entries[i], item);
        *item = view == COLLECTION_VALUES ? c->entries[i].value : c->entries[i].key;
        return XXEMUL_STATUS_OK;
    }
    *next = UINT32_MAX;
    *item = xxemul_dotnet_vm_default_value(vm, element);
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_current(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *element,
                                        const char *signature, xxemul_dotnet_value item, xxemul_dotnet_value *result)
{
    if (strcmp(signature, "()System.Object") || item.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        *result = item;
        return XXEMUL_STATUS_OK;
    } else {
        uint32_t reference;
        xxemul_status status = xxemul_dotnet_vm_box(vm, element->name, item, &reference);
        if (status == XXEMUL_STATUS_OK) *result = object_value(reference);
        return status;
    }
}

static xxemul_status collection_new_enumerator(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source,
                                              bcl_collection *c, unsigned view, const char *type_name,
                                              xxemul_dotnet_value *result)
{
    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, type_name);
    xxemul_dotnet_value field;
    xxemul_status status;
    if (type && type->element_type == 17) {
        *result = xxemul_dotnet_vm_default_value(vm, type);
        field = object_value(source);
        status = xxemul_dotnet_vm_struct_field(vm, type, result, &collection_object, 0, 1, &field);
        if (status != XXEMUL_STATUS_OK) return status;
        field = value(XXEMUL_DOTNET_VALUE_I4, c->version);
        return xxemul_dotnet_vm_struct_field(vm, type, result, &collection_int, 1, 1, &field);
    } else {
        bcl_object *enumerator;
        const xxemul_dotnet_type *element;
        status = collection_element_type(vm, c, view, &element);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!strcmp(type_name, "System.Collections.IEnumerator") || !strcmp(type_name, "System.Collections.IDictionaryEnumerator")) {
            status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.IEnumerator`1", 18, element, 1, &type);
            if (status != XXEMUL_STATUS_OK) return status;
            type_name = type->name;
        }
        status = new_host_object(h, vm, type_name, BCL_ENUMERATOR, &enumerator);
        if (status != XXEMUL_STATUS_OK) return status;
        enumerator->source = source;
        enumerator->channel = view;
        enumerator->index = c->version;
        enumerator->target = xxemul_dotnet_vm_default_value(vm, element);
        enumerator->codec = 1;
        *result = object_value(enumerator->reference);
        return XXEMUL_STATUS_OK;
    }
}

static xxemul_status collection_enumerator_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method,
                                               xxemul_dotnet_value receiver, bcl_object *record, const xxemul_dotnet_type *type,
                                               xxemul_dotnet_value *result)
{
    bcl_object *source;
    bcl_collection *c;
    xxemul_dotnet_value field, current;
    uint32_t reference, version, cursor;
    unsigned view;
    const xxemul_dotnet_type *element;
    xxemul_status status;
    int move = !strcmp(method->name, "MoveNext"), reset = !strcmp(method->name, "Reset");
    if (record) {
        reference = record->source;
        cursor = (uint32_t)record->position;
        version = (uint32_t)record->index;
        view = record->channel;
    } else {
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_object, 0, 0, &field);
        if (status != XXEMUL_STATUS_OK) return status;
        reference = (uint32_t)field.bits;
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_int, 1, 0, &field);
        if (status != XXEMUL_STATUS_OK) return status;
        version = (uint32_t)field.bits;
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_int, 2, 0, &field);
        if (status != XXEMUL_STATUS_OK) return status;
        cursor = (uint32_t)field.bits;
        view = collection_type_has(type->name, "+KeyCollection+") ? COLLECTION_KEYS :
               collection_type_has(type->name, "+ValueCollection+") ? COLLECTION_VALUES : 0u;
    }
    source = lookup(h, vm, reference);
    if (!source || !source->collection) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
    c = source->collection;
    if (view && view != COLLECTION_REVERSED && !collection_map(c)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!strcmp(method->name, "Dispose")) return XXEMUL_STATUS_OK;
    status = collection_element_type(vm, c, view, &element);
    if (status != XXEMUL_STATUS_OK) return status;
    if (move || reset) {
        status = collection_range_update(h, vm, c);
        if (status != XXEMUL_STATUS_OK) return status;
        if (version != c->version)
            return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
                c->kind == COLLECTION_QUEUE || c->kind == COLLECTION_STACK ?
                    "Collection was modified after the enumerator was instantiated." :
                    "Collection was modified; enumeration operation may not execute.", NULL);
        if (move) {
            status = collection_next(h, vm, c, view, element, &cursor, &current);
            if (status != XXEMUL_STATUS_OK) return status;
            *result = value(XXEMUL_DOTNET_VALUE_I4, cursor != UINT32_MAX);
        } else {
            cursor = 0;
            current = xxemul_dotnet_vm_default_value(vm, element);
        }
        if (record) {
            record->position = cursor;
            record->target = current;
        } else {
            field = value(XXEMUL_DOTNET_VALUE_I4, cursor);
            status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_int, 2, 1, &field);
            if (status != XXEMUL_STATUS_OK) return status;
            return xxemul_dotnet_vm_struct_field(vm, type, &receiver, element, 3, 1, &current);
        }
        return XXEMUL_STATUS_OK;
    }
    if (record && collection_map(c) && !view && (!strcmp(method->name, "get_Key") || !strcmp(method->name, "get_Value"))) {
        int key = !strcmp(method->name, "get_Key");
        xxemul_dotnet_value item;
        if (!cursor || cursor == UINT32_MAX)
            return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
                "Enumeration has either not started or has already finished.", NULL);
        status = xxemul_dotnet_vm_struct_field(vm, element, &record->target, element->arguments + !key, (unsigned)!key, 0, &item);
        return status == XXEMUL_STATUS_OK ? collection_current(vm, element->arguments + !key, "()System.Object", item, result) : status;
    }
    if (strcmp(method->name, "get_Current")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((!cursor || cursor == UINT32_MAX) && (!strcmp(method->type_name, "System.Collections.IEnumerator") ||
        c->kind == COLLECTION_QUEUE || c->kind == COLLECTION_STACK))
        return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
            collection_sorted(c) || c->kind == COLLECTION_LINKED_LIST ?
                "Enumerator is positioned before the first element or after the last element of the collection." :
            c->kind != COLLECTION_QUEUE && c->kind != COLLECTION_STACK ? "Enumeration has either not started or has already finished." :
            cursor ? "The enumeration has already completed." : "Enumeration has not started.  Call MoveNext.", NULL);
    if (record) current = record->target;
    else {
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, element, 3, 0, &current);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return collection_current(vm, element, method->signature, current, result);
}

static xxemul_status collection_default_comparer(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                               xxemul_dotnet_value *result)
{
    bcl_object *o;
    for (o = h->objects; o; o = o->next)
        if (o->vm == vm && o->kind == BCL_COMPARER && !o->codec && !strcmp(type->name, xxemul_dotnet_vm_object_type(vm, o->reference))) {
            *result = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    {
        xxemul_status status = new_host_object(h, vm, type->name, BCL_COMPARER, &o);
        if (status == XXEMUL_STATUS_OK) *result = object_value(o->reference);
        return status;
    }
}

static xxemul_status collection_comparer_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                            const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                            xxemul_dotnet_value *result)
{
    xxemul_status status;
    if (!count && !strcmp(m->name, "get_Default")) return collection_default_comparer(h, vm, type, result);
    if (count == 1 && !m->has_this && !strcmp(m->name, "Create")) {
        bcl_object *made;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "comparison");
        status = new_host_object(h, vm, type->name, BCL_COMPARER, &made);
        if (status != XXEMUL_STATUS_OK) return status;
        made->codec = COLLECTION_COMPARISON;
        made->source = (uint32_t)a[0].bits;
        *result = object_value(made->reference);
        return XXEMUL_STATUS_OK;
    }
    if (count == 3 && !strcmp(m->name, "Equals")) {
        int equal;
        status = collection_equal(vm, type->arguments, a[1], a[2], &equal);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)equal);
        return status;
    }
    if (count == 3 && !strcmp(m->name, "Compare")) {
        int32_t order;
        status = collection_order_by(h, vm, type->arguments, (uint32_t)a[0].bits, a[1], a[2], &order);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)order);
        return status;
    }
    if (count == 2 && !strcmp(m->name, "GetHashCode")) {
        uint32_t hash;
        status = collection_hash(vm, type->arguments, a[1], 0, &hash);
        if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
            return host_fail(h, status, "unsupported default hash code for %s", type->arguments->name);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, hash);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_string_comparer_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                                      bcl_object *record, const xxemul_dotnet_method_info *m,
                                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result)
{
    xxemul_status status;
    if (!count && !strcmp(m->signature, "()System.StringComparer")) {
        unsigned mode;
        if (!strcmp(m->name, "get_Ordinal")) mode = COLLECTION_ORDINAL;
        else if (!strcmp(m->name, "get_OrdinalIgnoreCase")) mode = COLLECTION_ORDINAL_IGNORE_CASE;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (record = h->objects; record; record = record->next)
            if (record->vm == vm && record->kind == BCL_COMPARER && record->codec == mode) break;
        if (!record) {
            status = new_host_object(h, vm, "System.StringComparer", BCL_COMPARER, &record);
            if (status != XXEMUL_STATUS_OK) return status;
            record->codec = mode;
        }
        *result = object_value(record->reference);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(m->name, ".ctor")) return XXEMUL_STATUS_OK; /* The base of a class of the program. */
    if (!record || record->kind != BCL_COMPARER || !record->codec) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 3 && (!strcmp(m->name, "Compare") || !strcmp(m->name, "Equals"))) {
        int32_t order;
        status = collection_ordinal_order(h, vm, record->codec, a[1], a[2], &order);
        if (status == XXEMUL_STATUS_OK)
            *result = value(XXEMUL_DOTNET_VALUE_I4, !strcmp(m->name, "Equals") ? (uint32_t)(order == 0) : (uint32_t)order);
        return status;
    }
    if (count == 2 && !strcmp(m->name, "GetHashCode")) {
        uint32_t hash;
        status = collection_value_hash(h, vm, &collection_string, record->reference, a[1], 0, &hash);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, hash);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_map_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, const char *name,
                                        const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result)
{
    xxemul_status status;
    uint32_t hash = 0, *link = NULL, index = 0;
    bcl_collection_entry *entry;
    int add = !strcmp(name, "Add"), set = !strcmp(name, "set_Item"), map = collection_map(c);
    int sorted = collection_sorted(c), found = 0;
    if (c->range_source && count >= 2) {
        bcl_collection *owner;
        int within;
        status = collection_range_contains(h, vm, c, a[1], &within);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!within) {
            if (add) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            if (count == 3 && !strcmp(name, "TryGetValue")) {
                status = xxemul_dotnet_vm_write_reference(vm, a[2], xxemul_dotnet_vm_default_value(vm, c->type->arguments));
                if (status != XXEMUL_STATUS_OK) return status;
            } else if (count != 2 || (strcmp(name, "Remove") && strcmp(name, "Contains")))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
            return XXEMUL_STATUS_OK;
        }
        /* The comparer above may have changed the owner; never search the
         * borrowed entries of the range itself. */
        owner = collection_range_owner(h, vm, c);
        return owner ? collection_map_call(h, vm, owner, name, a, count, result) : XXEMUL_STATUS_INVALID_IMAGE;
    }
    if (map && count == 2 && (!strcmp(name, "ContainsValue") ||
        (c->kind == COLLECTION_SORTED_LIST && !strcmp(name, "IndexOfValue")))) {
        uint32_t i, version = c->version;
        for (i = 0; i < c->used; ++i) {
            int equal;
            if (!c->entries[i].occupied) continue;
            status = collection_equal(vm, c->type->arguments + 1, c->entries[i].value, a[1], &equal);
            if (status != XXEMUL_STATUS_OK) return status;
            if (version != c->version) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
            if (equal) break;
        }
        *result = value(XXEMUL_DOTNET_VALUE_I4, !strcmp(name, "IndexOfValue") ? (i < c->used ? i : UINT32_MAX) : i < c->used);
        return XXEMUL_STATUS_OK;
    }
    if (c->kind == COLLECTION_SORTED_LIST && count == 2 && !strcmp(name, "RemoveAt")) {
        int64_t position;
        if (!integer(a[1], &position) || position < 0 || position >= c->count)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Index was out of range. Must be non-negative and less than the size of the collection.", "index");
        collection_sorted_remove(c, (uint32_t)position);
        return XXEMUL_STATUS_OK;
    }
    if (count < 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (sorted) {
        status = collection_check_key(vm, c, a[1]);
        if (status == XXEMUL_STATUS_OK) status = collection_sorted_find(h, vm, c, a[1], &index, &found);
    } else {
        status = collection_find(h, vm, c, a[1], &hash, &link);
        if (status == XXEMUL_STATUS_OK && link && *link) {
            index = *link - 1;
            found = 1;
        }
    }
    if (status != XXEMUL_STATUS_OK) return status;
    entry = found ? &c->entries[index] : NULL;
    /* The CLR's tree may rebalance while it looks for the place: Add of a
     * present item and Remove of a missing one end enumerations as well. */
    if (c->count && (c->kind == COLLECTION_SORTED_SET || c->kind == COLLECTION_SORTED_DICTIONARY) &&
        ((add && count == (map ? 3u : 2u) && entry) || (!entry && count == 2 && !strcmp(name, "Remove"))))
        ++c->version;
    if ((add || set) && count == (map ? 3u : 2u)) {
        if (entry) {
            if (set && map) {
                entry->value = a[2];
                ++c->version;
            } else if (map) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                sorted ? "An entry with the same key already exists." : "An item with the same key has already been added.", NULL);
            else *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
            return XXEMUL_STATUS_OK;
        }
        xxemul_dotnet_value item = map ? a[2] : value(XXEMUL_DOTNET_VALUE_VOID, 0);
        status = sorted ? collection_sorted_insert(h, c, index, a[1], item) : collection_insert(h, c, hash, a[1], item);
        if (!map && status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return status;
    }
    if (count == 2 && (!strcmp(name, map ? "ContainsKey" : "Contains") || !strcmp(name, "Remove"))) {
        if (entry && !strcmp(name, "Remove")) {
            if (sorted) collection_sorted_remove(c, index);
            else collection_remove(c, link);
        }
        *result = value(XXEMUL_DOTNET_VALUE_I4, entry != NULL);
        return XXEMUL_STATUS_OK;
    }
    if (map && count == 2 && !strcmp(name, "get_Item")) {
        if (!entry) return xxemul_dotnet_vm_raise_type(vm, "System.Collections.Generic.KeyNotFoundException");
        *result = entry->value;
        return XXEMUL_STATUS_OK;
    }
    if (c->kind == COLLECTION_SORTED_LIST && count == 2 && !strcmp(name, "IndexOfKey")) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, found ? index : UINT32_MAX);
        return XXEMUL_STATUS_OK;
    }
    if (map && count == 3 && !strcmp(name, "TryGetValue")) {
        xxemul_dotnet_value item = entry ? entry->value : xxemul_dotnet_vm_default_value(vm, c->type->arguments + 1);
        status = xxemul_dotnet_vm_write_reference(vm, a[2], item);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, entry != NULL);
        return status;
    }
    if (!map && count == 3 && !strcmp(name, "TryGetValue")) {
        xxemul_dotnet_value item = entry ? entry->key : xxemul_dotnet_vm_default_value(vm, c->type->arguments);
        status = xxemul_dotnet_vm_write_reference(vm, a[2], item);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, entry != NULL);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_vector_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, const char *name,
                                            const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result)
{
    uint32_t i;
    int64_t index;
    int list = c->kind == COLLECTION_LIST;
    if (count == 2 && !strcmp(name, list ? "Add" : c->kind == COLLECTION_QUEUE ? "Enqueue" : "Push"))
        return collection_append(h, c, a[1]);
    if (list && count == 1 && !strcmp(name, "get_Capacity")) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, c->capacity);
        return XXEMUL_STATUS_OK;
    }
    if (list && count == 2 && !strcmp(name, "set_Capacity")) {
        if (!integer(a[1], &index) || index < (int64_t)c->count || index > INT32_MAX)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "capacity was less than the current size.", "value");
        return collection_resize(h, c, (uint32_t)index);
    }
    if (list && !strcmp(name, "BinarySearch") && (count == 2 || count == 3 || count == 5)) {
        int64_t start = 0, length = c->count;
        uint32_t version = c->version, low, high, comparer = count == 2 ? 0u : (uint32_t)a[count - 1].bits;
        xxemul_dotnet_value needle = a[count == 5 ? 3 : 1];
        if (count == 5 && (!integer(a[1], &start) || !integer(a[2], &length))) return XXEMUL_STATUS_DECODE_ERROR;
        if (start < 0 || length < 0)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.",
                start < 0 ? "index" : "count");
        if (start > c->count || length > (int64_t)c->count - start)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                "Offset and length were out of bounds for the array or count is greater than the number of elements from index to the end of the source collection.", NULL);
        low = (uint32_t)start;
        high = low + (uint32_t)length;
        while (low < high) {
            uint32_t middle = low + (high - low - 1) / 2;
            int32_t order;
            xxemul_status status = collection_order_by(h, vm, c->type->arguments, comparer, c->items[middle], needle, &order);
            if (status != XXEMUL_STATUS_OK) return status;
            if (version != c->version) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
            if (!order) {
                *result = value(XXEMUL_DOTNET_VALUE_I4, middle);
                return XXEMUL_STATUS_OK;
            }
            if (order < 0) low = middle + 1;
            else high = middle;
        }
        *result = value(XXEMUL_DOTNET_VALUE_I4, ~low);
        return XXEMUL_STATUS_OK;
    }
    if (list && ((count == 2 && (!strcmp(name, "get_Item") || !strcmp(name, "RemoveAt"))) ||
                 (count == 3 && (!strcmp(name, "set_Item") || !strcmp(name, "Insert"))))) {
        int insert = !strcmp(name, "Insert");
        if (!integer(a[1], &index) || index < 0 || index > (int64_t)c->count || (!insert && index == c->count))
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                insert ? "Index must be within the bounds of the List." :
                "Index was out of range. Must be non-negative and less than the size of the collection.", "index");
        i = (uint32_t)index;
        if (!strcmp(name, "get_Item")) {
            *result = c->items[i];
            return XXEMUL_STATUS_OK;
        }
        if (insert) {
            xxemul_status status = collection_reserve(h, c, c->count + 1);
            if (status != XXEMUL_STATUS_OK) return status;
            memmove(&c->items[i + 1], &c->items[i], (c->count - i) * sizeof(*c->items));
            ++c->count;
            c->items[i] = a[2];
        } else if (count == 3) c->items[i] = a[2];
        else {
            --c->count;
            memmove(&c->items[i], &c->items[i + 1], (c->count - i) * sizeof(*c->items));
        }
        ++c->version;
        return XXEMUL_STATUS_OK;
    }
    if (!list && count == 1 && (!strcmp(name, "Peek") || !strcmp(name, c->kind == COLLECTION_QUEUE ? "Dequeue" : "Pop"))) {
        if (!c->count) return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
            c->kind == COLLECTION_QUEUE ? "Queue empty." : "Stack empty.", NULL);
        *result = c->items[collection_item_index(c, 0)];
        if (strcmp(name, "Peek")) {
            --c->count;
            if (c->kind == COLLECTION_QUEUE) c->head = (c->head + 1) % c->capacity;
            ++c->version;
        }
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && (!strcmp(name, "Contains") || (list && (!strcmp(name, "IndexOf") || !strcmp(name, "Remove"))))) {
        uint32_t version = c->version;
        int found = 0;
        for (i = 0; i < c->count; ++i) {
            xxemul_status status = collection_equal(vm, c->type->arguments, c->items[collection_item_index(c, i)], a[1], &found);
            if (status != XXEMUL_STATUS_OK) return status;
            if (version != c->version) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
            if (found) break;
        }
        if (!strcmp(name, "IndexOf")) *result = value(XXEMUL_DOTNET_VALUE_I4, found ? i : UINT32_MAX);
        else {
            if (found && !strcmp(name, "Remove")) {
                --c->count;
                memmove(&c->items[i], &c->items[i + 1], (c->count - i) * sizeof(*c->items));
                ++c->version;
            }
            *result = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)found);
        }
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status collection_array(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, unsigned view, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_type *element;
    uint32_t next = 0, i, array;
    xxemul_status status = collection_element_type(vm, c, view, &element);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_dotnet_vm_new_array(vm, element->name, c->count, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0; i < c->count; ++i) {
        xxemul_dotnet_value item;
        status = collection_next(h, vm, c, view, element, &next, &item);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_dotnet_vm_array_set(vm, array, i, item);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    *result = object_value(array);
    return XXEMUL_STATUS_OK;
}

typedef struct collection_sequence {
    xxemul_dotnet_bcl_host *host;
    xxemul_dotnet_vm *vm;
    bcl_collection *target;
    const xxemul_dotnet_type *element;
    const char *method;
} collection_sequence;

static xxemul_status collection_append_item(void *context, xxemul_dotnet_value item, int *stop)
{
    collection_sequence *sequence = context;
    xxemul_dotnet_bcl_host *h = sequence->host;
    xxemul_dotnet_vm *vm = sequence->vm;
    bcl_collection *c = sequence->target;
    xxemul_dotnet_value ignored;
    xxemul_status status;
    (void)stop;
    if (collection_associative(c) && !collection_map(c)) {
        xxemul_dotnet_value args[2] = {object_value(0), item};
        return collection_map_call(h, vm, c, sequence->method, args, 2, &ignored);
    }
    if (collection_map(c)) {
        const xxemul_dotnet_type *element = sequence->element;
        xxemul_dotnet_value args[3] = {object_value(0)};
        bcl_root root = {.values = {&args[1], &args[2]}};
        status = xxemul_dotnet_vm_struct_field(vm, element, &item, element->arguments, 0, 0, &args[1]);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, element, &item, element->arguments + 1, 1, 0, &args[2]);
        if (status != XXEMUL_STATUS_OK) return status;
        host_root(h, vm, &root);
        status = collection_map_call(h, vm, c, "Add", args, 3, &ignored);
        host_unroot(h, &root);
        return status;
    }
    if (c->kind == COLLECTION_LINKED_LIST) {
        bcl_object *node;
        status = collection_linked_new(h, vm, c, item, &node);
        if (status == XXEMUL_STATUS_OK)
            collection_linked_insert(c, node, collection_linked_node(h, vm, c->tail), NULL);
        return status;
    }
    return collection_append(h, c, item);
}

static xxemul_status collection_apply_sequence(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                                 uint32_t source, const char *method)
{
    collection_sequence sequence = {h, vm, c, NULL, method};
    xxemul_status status;
    if (!source) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "other");
    status = collection_element_type(vm, c, 0, &sequence.element);
    if (status != XXEMUL_STATUS_OK) return status;
    return linq_each(h, vm, source, sequence.element, collection_append_item, &sequence);
}

/* List<T> asks an ICollection<T> for its count and makes room once: a new
 * list gets exactly that capacity. Queue<T> and Stack<T> are not one. */
static xxemul_status collection_list_room(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, uint32_t source,
                                          int exact)
{
    const bcl_object *record = source ? lookup(h, vm, source) : NULL;
    size_t length = 0;
    if (c->kind != COLLECTION_LIST) return XXEMUL_STATUS_OK;
    if (record && record->kind == BCL_COLLECTION_VIEW) record = lookup(h, vm, record->source);
    if (record && record->kind == BCL_COLLECTION && record->collection && !record->collection->range_source &&
        record->collection->kind != COLLECTION_QUEUE && record->collection->kind != COLLECTION_STACK)
        length = record->collection->count;
    else if (record || !source || xxemul_dotnet_vm_array_length(vm, source, &length) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_OK;
    if (!length || length > UINT32_MAX - c->count) return XXEMUL_STATUS_OK;
    return exact && !c->capacity ? collection_resize(h, c, (uint32_t)length) : collection_reserve(h, c, c->count + (uint32_t)length);
}

static xxemul_status collection_append_sequence(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, uint32_t source)
{
    bcl_object *record = source ? lookup(h, vm, source) : NULL;
    /* A read-only wrapper is a counted collection: the CLR copies it in one step. */
    if (record && record->kind == BCL_COLLECTION_VIEW && record->channel == COLLECTION_READONLY && c->kind == COLLECTION_LIST) {
        bcl_object *wrapped = lookup(h, vm, record->source);
        if (wrapped && wrapped->kind == BCL_COLLECTION && wrapped->collection == c) record = wrapped;
    }
    if (record && record->collection == c) {
        if (c->kind == COLLECTION_LIST && c->count) {
            uint32_t count = c->count;
            xxemul_status status = collection_reserve(h, c, count * 2u);
            if (status != XXEMUL_STATUS_OK) return status;
            memcpy(c->items + count, c->items, count * sizeof(*c->items));
            c->count += count;
            ++c->version;
        }
        return XXEMUL_STATUS_OK;
    }
    return collection_apply_sequence(h, vm, c, source, "Add");
}

static void collection_clear_entries(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c)
{
    if (c->range_source) {
        bcl_collection *owner = collection_range_owner(h, vm, c);
        if (c->count) {
            uint32_t start = (uint32_t)(c->entries - owner->entries), end = start + c->count;
            memmove(owner->entries + start, owner->entries + end, (owner->count - end) * sizeof(*owner->entries));
            owner->count -= c->count;
            owner->used = owner->count;
            ++owner->version;
        }
        return;
    }
    if (c->buckets && c->used) memset(c->buckets, 0, c->capacity * sizeof(*c->buckets));
    if (c->count || c->kind != COLLECTION_DICTIONARY) ++c->version;
    c->count = c->head = c->used = c->free_slot = 0;
}

typedef enum collection_set_op {
    SET_NONE, SET_UNION, SET_INTERSECT, SET_EXCEPT, SET_SYMMETRIC,
    SET_SUBSET, SET_PROPER_SUBSET, SET_SUPERSET, SET_PROPER_SUPERSET, SET_OVERLAPS, SET_EQUAL
} collection_set_op;

static collection_set_op collection_set_operation(const char *name)
{
    if (!strcmp(name, "UnionWith")) return SET_UNION;
    if (!strcmp(name, "IntersectWith")) return SET_INTERSECT;
    if (!strcmp(name, "ExceptWith")) return SET_EXCEPT;
    if (!strcmp(name, "SymmetricExceptWith")) return SET_SYMMETRIC;
    if (!strcmp(name, "IsSubsetOf")) return SET_SUBSET;
    if (!strcmp(name, "IsProperSubsetOf")) return SET_PROPER_SUBSET;
    if (!strcmp(name, "IsSupersetOf")) return SET_SUPERSET;
    if (!strcmp(name, "IsProperSupersetOf")) return SET_PROPER_SUPERSET;
    if (!strcmp(name, "Overlaps")) return SET_OVERLAPS;
    if (!strcmp(name, "SetEquals")) return SET_EQUAL;
    return SET_NONE;
}

static xxemul_status collection_set_item(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                         const char *method, xxemul_dotnet_value key, int *changed)
{
    xxemul_dotnet_value args[] = {object_value(c->owner), key}, result;
    xxemul_status status = collection_map_call(h, vm, c, method, args, 2, &result);
    if (status == XXEMUL_STATUS_OK) *changed = result.bits != 0;
    return status;
}

/* Enumerable.Contains asks an ICollection<T> itself: a set and the keys of
 * a dictionary answer with their own comparer. */
static xxemul_status collection_own_contains(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source,
                                             xxemul_dotnet_value item, xxemul_dotnet_value *result, int *handled)
{
    bcl_object *record = lookup(h, vm, source);
    unsigned view = record && record->kind == BCL_COLLECTION_VIEW ? record->channel : 0;
    xxemul_dotnet_value arguments[2];
    bcl_collection *c;
    xxemul_status status;
    *handled = 0;
    if (!record || (record->kind != BCL_COLLECTION && view != COLLECTION_KEYS)) return XXEMUL_STATUS_OK;
    if (view) record = lookup(h, vm, record->source);
    c = record ? record->collection : NULL;
    if (!c || !c->comparer || c->range_source ||
        (view ? !collection_map(c) : c->kind != COLLECTION_SET && c->kind != COLLECTION_SORTED_SET))
        return XXEMUL_STATUS_OK;
    arguments[0] = object_value(record->reference);
    arguments[1] = item;
    status = collection_map_call(h, vm, c, view ? "ContainsKey" : "Contains", arguments, 2, result);
    if (status != XXEMUL_STATUS_OK) return status;
    *result = value(XXEMUL_DOTNET_VALUE_I4, result->bits != 0);
    *handled = 1;
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_ordering_equal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                               const bcl_collection *c, const bcl_collection *other, int *equal)
{
    bcl_object *left = c->comparer ? lookup(h, vm, c->comparer) : NULL;
    bcl_object *right = other->comparer ? lookup(h, vm, other->comparer) : NULL;
    xxemul_dotnet_value args[] = {object_value(c->comparer), object_value(other->comparer)}, result;
    xxemul_status status;
    int handled;
    if (!c->comparer || (left && left->kind == BCL_COMPARER)) {
        *equal = (!left || left->codec != COLLECTION_COMPARISON || left == right) && (!other->comparer || (right && right->kind == BCL_COMPARER)) &&
                 (left ? left->codec : 0) == (right ? right->codec : 0);
        return XXEMUL_STATUS_OK;
    }
    if (!other->comparer) {
        const xxemul_dotnet_type *type;
        status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.Comparer`1", 18, c->type->arguments, 1, &type);
        if (status == XXEMUL_STATUS_OK) status = collection_default_comparer(h, vm, type, &args[1]);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_EQUALS, args, 2, &result, &handled);
    if (status == XXEMUL_STATUS_OK) *equal = handled ? result.bits != 0 : c->comparer == other->comparer;
    return status;
}

static void collection_sorted_set_replace(xxemul_dotnet_bcl_host *h, bcl_collection *c, const bcl_collection *replacement)
{
    collection_free_storage(h, c);
    c->entries = replacement->entries;
    c->capacity = replacement->capacity;
    c->used = c->count = replacement->count;
    ++c->version;
}

static xxemul_status collection_sorted_set_merge(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                                const bcl_collection *other, int union_with)
{
    const bcl_collection *source_owner = other->range_source ? collection_range_owner(h, vm, other) : other;
    bcl_collection merged = {.kind = c->kind};
    uint32_t i = 0, j = 0, version = c->version, source_version, capacity;
    xxemul_status status;
    if (!source_owner) return XXEMUL_STATUS_INVALID_IMAGE;
    source_version = source_owner->version;
    if (union_with && other->count > UINT32_MAX - c->count) return XXEMUL_STATUS_LIMIT_REACHED;
    capacity = union_with ? c->count + other->count : (c->count < other->count ? c->count : other->count);
    status = collection_resize(h, &merged, capacity);
    if (status != XXEMUL_STATUS_OK) return status;

    /* Framework's sorted merge keeps the incoming item when the keys compare equal. */
    while (i < c->count && j < other->count) {
        int32_t order;
        status = collection_order_by(h, vm, c->type->arguments, c->comparer, c->entries[i].key, other->entries[j].key, &order);
        if (status == XXEMUL_STATUS_OK && (version != c->version || source_version != source_owner->version))
            status = xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        if (status != XXEMUL_STATUS_OK) {
            collection_free_storage(h, &merged);
            return status;
        }
        if (order < 0) {
            if (union_with) merged.entries[merged.count++] = c->entries[i];
        } else if (union_with || !order) {
            merged.entries[merged.count++] = other->entries[j];
        }
        if (order <= 0) ++i;
        if (order >= 0) ++j;
    }
    if (union_with) {
        while (i < c->count) merged.entries[merged.count++] = c->entries[i++];
        while (j < other->count) merged.entries[merged.count++] = other->entries[j++];
    }
    collection_sorted_set_replace(h, c, &merged);
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_sorted_set_copy_for_union(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                                         bcl_collection *c, const bcl_collection *other)
{
    bcl_collection copy = {.kind = c->kind, .type = c->type, .comparer = c->comparer};
    uint32_t version = c->version, count = other->count;
    xxemul_status status = collection_append_sequence(h, vm, &copy, other->owner);
    if (status == XXEMUL_STATUS_OK && version != c->version)
        status = xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    /* Framework sorts the whole copy before removing duplicates. Its sort
     * can reorder equivalent items when the input exceeds 16 elements. */
    if (status == XXEMUL_STATUS_OK && count > 16 && copy.count != count)
        status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION,
                           "SortedSet.UnionWith requires Framework sort order for equivalent keys from a different comparer");
    if (status == XXEMUL_STATUS_OK) collection_sorted_set_replace(h, c, &copy);
    else collection_free_storage(h, &copy);
    return status;
}

typedef struct collection_set_intersection {
    xxemul_dotnet_bcl_host *host;
    xxemul_dotnet_vm *vm;
    bcl_collection *target;
    bcl_collection matches;
} collection_set_intersection;

static xxemul_status collection_sorted_set_match(void *context, xxemul_dotnet_value item, int *stop)
{
    collection_set_intersection *intersection = context;
    xxemul_dotnet_bcl_host *h = intersection->host;
    xxemul_dotnet_vm *vm = intersection->vm;
    bcl_collection *c = intersection->target;
    int found;
    xxemul_status status = collection_set_item(h, vm, c, "Contains", item, &found);
    (void)stop;
    if (status != XXEMUL_STATUS_OK || !found) return status;

    /* Removing each match takes the first equivalent item and lets iterators
     * observe the same changes when advancing to the next item. */
    status = collection_append(h, &intersection->matches, item);
    if (status == XXEMUL_STATUS_OK) status = collection_set_item(h, vm, c, "Remove", item, &found);
    return status;
}

static xxemul_status collection_sorted_set_operation(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                                    uint32_t source, int union_with)
{
    bcl_object *record = lookup(h, vm, source);
    xxemul_status status;
    if (!union_with && !c->count) return XXEMUL_STATUS_OK;
    if (!c->range_source && record && record->kind == BCL_COLLECTION && record->collection &&
        record->collection->kind == COLLECTION_SORTED_SET && !strcmp(record->collection->type->name, c->type->name)) {
        bcl_collection *other = record->collection;
        int equal;
        status = collection_ordering_equal(h, vm, c, other, &equal);
        if (status != XXEMUL_STATUS_OK) return status;
        if (equal || (union_with && !c->count)) {
            status = collection_range_update(h, vm, other);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!equal) return collection_sorted_set_copy_for_union(h, vm, c, other);
            if (!union_with || !c->count || other->count > c->count / 2)
                return collection_sorted_set_merge(h, vm, c, other, union_with);
        }
    }
    if (union_with) return collection_append_sequence(h, vm, c, source);
    {
        collection_set_intersection intersection = {h, vm, c, {.kind = COLLECTION_LIST}};
        uint32_t i;
        status = linq_each(h, vm, source, c->type->arguments, collection_sorted_set_match, &intersection);
        if (status == XXEMUL_STATUS_OK) status = collection_range_update(h, vm, c);
        if (status == XXEMUL_STATUS_OK) {
            collection_clear_entries(h, vm, c);
            for (i = 0; i < intersection.matches.count && status == XXEMUL_STATUS_OK; ++i) {
                int added;
                status = collection_set_item(h, vm, c, "Add", intersection.matches.items[i], &added);
            }
        }
        collection_free_storage(h, &intersection.matches);
        return status;
    }
}

typedef struct collection_set_probe {
    xxemul_dotnet_bcl_host *host;
    xxemul_dotnet_vm *vm;
    bcl_collection *target;
    int overlap, answer;
} collection_set_probe;

static xxemul_status collection_set_probe_item(void *context, xxemul_dotnet_value item, int *stop)
{
    collection_set_probe *probe = context;
    int present = 0;
    xxemul_status status = collection_range_update(probe->host, probe->vm, probe->target);
    if (status == XXEMUL_STATUS_OK) status = collection_set_item(probe->host, probe->vm, probe->target, "Contains", item, &present);
    if (status == XXEMUL_STATUS_OK && present == probe->overlap) {
        probe->answer = probe->overlap;
        *stop = 1;
    }
    return status;
}

static xxemul_status collection_set_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                         collection_set_op operation, uint32_t source, xxemul_dotnet_value *result)
{
    bcl_collection other = {.kind = c->kind, .type = c->type, .comparer = c->comparer};
    uint32_t i, matched = 0, version = c->version;
    int answer = 0;
    xxemul_status status;
    if (!source) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "collection");
    if (source == c->owner) {
        if (operation == SET_EXCEPT || operation == SET_SYMMETRIC) collection_clear_entries(h, vm, c);
        if (operation >= SET_SUBSET) {
            answer = operation == SET_EQUAL || operation == SET_SUBSET || operation == SET_SUPERSET ||
                     (operation == SET_OVERLAPS && c->count != 0);
            *result = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)answer);
        }
        return XXEMUL_STATUS_OK;
    }
    if (c->kind == COLLECTION_SORTED_SET && (operation == SET_UNION || operation == SET_INTERSECT))
        return collection_sorted_set_operation(h, vm, c, source, operation == SET_UNION);
    if (operation == SET_UNION) return collection_append_sequence(h, vm, c, source);
    if (operation == SET_EXCEPT) return c->count ? collection_apply_sequence(h, vm, c, source, "Remove") : XXEMUL_STATUS_OK;
    if (!c->count && (operation == SET_INTERSECT || operation == SET_SUBSET ||
        operation == SET_PROPER_SUPERSET || operation == SET_OVERLAPS)) {
        if (operation >= SET_SUBSET) *result = value(XXEMUL_DOTNET_VALUE_I4, operation == SET_SUBSET);
        return XXEMUL_STATUS_OK;
    }
    if (operation == SET_OVERLAPS || operation == SET_SUPERSET) {
        collection_set_probe probe = {h, vm, c, operation == SET_OVERLAPS, operation == SET_SUPERSET};
        status = linq_each(h, vm, source, c->type->arguments, collection_set_probe_item, &probe);
        if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)probe.answer);
        return status;
    }
    status = collection_apply_sequence(h, vm, &other, source, "Add");
    if (status == XXEMUL_STATUS_OK) status = collection_range_update(h, vm, c);
    /* A hash set has no version check here in the CLR; the steps below read it afresh. */
    if (status == XXEMUL_STATUS_OK && version != c->version && c->kind != COLLECTION_SET)
        status = xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    if (status != XXEMUL_STATUS_OK) goto done;
    if (operation == SET_SYMMETRIC && c->kind == COLLECTION_SET) {
        /* As HashSet<T> in the CLR for a source that is not a set with the
         * same comparer: add the new items first, then remove the common
         * ones in slot order. The order decides which slots later items take. */
        const bcl_object *record = lookup(h, vm, source);
        if (!(record && record->kind == BCL_COLLECTION && record->collection && record->collection->kind == COLLECTION_SET &&
              record->collection->comparer == c->comparer)) {
            uint32_t original = c->used;
            uint8_t *marks = host_alloc(h, original);
            if (!marks) {
                status = XXEMUL_STATUS_LIMIT_REACHED;
                goto done;
            }
            memset(marks, 0, original);
            for (i = 0; i < other.used && status == XXEMUL_STATUS_OK; ++i) {
                uint32_t hash, *link, slot;
                int added;
                if (!other.entries[i].occupied) continue;
                status = collection_find(h, vm, c, other.entries[i].key, &hash, &link);
                if (status != XXEMUL_STATUS_OK) break;
                if (link && *link) {
                    slot = *link - 1;
                    if (slot < original && !marks[slot]) marks[slot] = 1;
                    continue;
                }
                slot = c->free_slot ? c->free_slot - 1 : c->used;
                status = collection_set_item(h, vm, c, "Add", other.entries[i].key, &added);
                if (status == XXEMUL_STATUS_OK && added && slot < original) marks[slot] = 2;
            }
            for (i = 0; i < original && i < c->used && status == XXEMUL_STATUS_OK; ++i) {
                int removed;
                if (marks[i] == 1 && c->entries[i].occupied)
                    status = collection_set_item(h, vm, c, "Remove", c->entries[i].key, &removed);
            }
            host_free(h, marks, original);
            goto done;
        }
    }
    if (operation == SET_SYMMETRIC) {
        /* A view of this very set is enumerated while the set changes: the
         * CLR stops at the second item. */
        const bcl_object *record = lookup(h, vm, source);
        int live = record && record->kind == BCL_COLLECTION && record->collection && record->collection->range_source &&
                   collection_range_owner(h, vm, record->collection) == c;
        for (i = 0; i < other.used; ++i) {
            int removed;
            if (!other.entries[i].occupied) continue;
            status = collection_set_item(h, vm, c, "Remove", other.entries[i].key, &removed);
            if (status == XXEMUL_STATUS_OK && !removed)
                status = collection_set_item(h, vm, c, "Add", other.entries[i].key, &removed);
            if (status == XXEMUL_STATUS_OK && live && other.count > 1)
                status = xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
            if (status != XXEMUL_STATUS_OK) goto done;
        }
        goto done;
    }
    /* HashSet<T>.IntersectWith removes in slot order, which decides the slots of later items. */
    for (i = operation == SET_INTERSECT ? 1 : c->used; operation == SET_INTERSECT ? i <= c->used : i != 0;
         operation == SET_INTERSECT ? ++i : --i) {
        xxemul_dotnet_value key;
        int present;
        if (!c->entries[i - 1].occupied) continue;
        key = c->entries[i - 1].key;
        version = c->version;
        status = collection_set_item(h, vm, &other, "Contains", key, &present);
        if (status == XXEMUL_STATUS_OK) status = collection_range_update(h, vm, c);
        if (status == XXEMUL_STATUS_OK && version != c->version)
            status = xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        if (status != XXEMUL_STATUS_OK) goto done;
        if (present) {
            ++matched;
        } else if (operation == SET_INTERSECT) {
            status = collection_set_item(h, vm, c, "Remove", key, &present);
            if (status == XXEMUL_STATUS_OK) status = collection_range_update(h, vm, c);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
    }
    switch (operation) {
        case SET_SUBSET: answer = matched == c->count; break;
        case SET_PROPER_SUBSET: answer = matched == c->count && c->count < other.count; break;
        case SET_PROPER_SUPERSET: answer = matched == other.count && other.count < c->count; break;
        case SET_EQUAL: answer = matched == c->count && matched == other.count; break;
        default: break;
    }
    if (operation >= SET_SUBSET) *result = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)answer);
done:
    collection_free_storage(h, &other);
    return status;
}

static xxemul_status collection_create(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                       bcl_collection_kind kind, const xxemul_dotnet_method_info *m,
                                       const xxemul_dotnet_value *a, size_t count)
{
    bcl_object *record;
    bcl_collection *c;
    int64_t capacity = 0;
    uint32_t source = 0;
    xxemul_status status;
    uint32_t comparer = 0;
    const char *last = collection_last_parameter(m->signature);
    int takes_comparer = collection_type_is(last, "System.Collections.Generic.IEqualityComparer`1") ||
                         collection_type_is(last, "System.Collections.Generic.IComparer`1");
    if (count < 1 || count > 3 || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count > 1) {
        if (a[1].kind == XXEMUL_DOTNET_VALUE_I4) {
            if (!integer(a[1], &capacity) || capacity < 0 || capacity > INT32_MAX)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    kind == COLLECTION_DICTIONARY ? NULL : "Non-negative number required.", "capacity");
        } else if (a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
                   (strstr(m->signature, "(System.Collections.Generic.IEnumerable`1<") ||
                    strstr(m->signature, "(System.Collections.Generic.IDictionary`2<"))) {
            if (!a[1].bits)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL,
                                                     strstr(m->signature, "IDictionary`2<") ? "dictionary" : "collection");
            source = (uint32_t)a[1].bits;
        } else if (!takes_comparer) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (takes_comparer) {
        if (count < 2 || a[count - 1].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        comparer = (uint32_t)a[count - 1].bits;
    }
    record = attach(h, vm, (uint32_t)a[0].bits, BCL_COLLECTION);
    if (!record) return XXEMUL_STATUS_LIMIT_REACHED;
    if (record->collection) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    c = host_alloc(h, sizeof(*c));
    if (!c) return XXEMUL_STATUS_LIMIT_REACHED;
    c->kind = kind;
    c->vm = vm;
    c->type = type;
    c->comparer = comparer;
    c->owner = record->reference;
    record->collection = c;
    c->room = (uint32_t)capacity;
    status = collection_hashed(c) ? collection_reserve(h, c, (uint32_t)capacity) : collection_resize(h, c, (uint32_t)capacity);
    if (status == XXEMUL_STATUS_OK && source) status = collection_list_room(h, vm, c, source, 1);
    if (status == XXEMUL_STATUS_OK && source && kind == COLLECTION_SORTED_LIST) {
        const bcl_object *from = lookup(h, vm, source);
        if (from && from->kind == BCL_COLLECTION && from->collection) c->room = from->collection->count;
    }
    if (status == XXEMUL_STATUS_OK && source) {
        unsigned scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
        status = collection_append_sequence(h, vm, c, source);
        xxemul_dotnet_vm_collect_callbacks(vm, scope);
    }
    return status;
}

static xxemul_status collection_view(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *parent,
                                      const char *type, unsigned view, xxemul_dotnet_value *result)
{
    bcl_object *record;
    xxemul_status status;
    record = NULL;
    if (view != COLLECTION_READONLY) {
        for (record = h->objects; record; record = record->next)
            if (record->vm == vm && record->kind == BCL_COLLECTION_VIEW && record->source == parent->reference && record->channel == view)
                break;
    }
    if (!record) {
        status = new_host_object(h, vm, type, BCL_COLLECTION_VIEW, &record);
        if (status != XXEMUL_STATUS_OK) return status;
        record->source = parent->reference;
        record->channel = view;
    }
    *result = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

/* List<T>.Sort and Array.Sort as the .NET Framework 4.x does them, so that
 * equal elements end in the same places: introsort for a program built for
 * 4.5 or later, the older depth limited quicksort otherwise. */
typedef struct collection_sorter {
    xxemul_dotnet_bcl_host *h;
    xxemul_dotnet_vm *vm;
    bcl_collection *c;
    xxemul_dotnet_value *keys, held; /* held: a key that is in no slot for a while */
    ptrdiff_t count;
    size_t *order; /* Optional item permutation for Array.Sort(keys, items). */
    uint32_t comparison, comparer, version;
    int natural; /* IComparable<T> of the elements: the variant without a comparer */
    int stopped, bogus, modified;
    xxemul_status status;
} collection_sorter;

/* The list keeps the keys as they are now, as after an exception in place. */
static void collection_sort_stop(collection_sorter *s, xxemul_status status)
{
    if (s->stopped) return;
    s->stopped = 1;
    s->status = status;
    if (s->version == s->c->version) memcpy(s->c->items, s->keys, (size_t)s->count * sizeof(*s->keys));
}

static int32_t collection_sort_order(collection_sorter *s, xxemul_dotnet_value a, xxemul_dotnet_value b)
{
    int32_t order = 0;
    xxemul_status status;
    if (s->stopped) return 0;
    if (s->comparison) {
        xxemul_dotnet_value args[2] = {a, b}, result;
        int64_t compare = 0;
        status = xxemul_dotnet_vm_invoke_delegate(s->vm, s->comparison, args, 2, &result);
        if (status == XXEMUL_STATUS_OK && !integer(result, &compare)) status = XXEMUL_STATUS_DECODE_ERROR;
        order = (int32_t)compare;
    } else status = collection_order_by(s->h, s->vm, s->c->type->arguments, s->comparer, a, b, &order);
    if (status == XXEMUL_STATUS_OK && s->version != s->c->version) {
        s->modified = 1;
        status = xxemul_dotnet_vm_raise_detail(s->vm, "System.InvalidOperationException",
            "Collection was modified; enumeration operation may not execute.", NULL);
    }
    if (status == XXEMUL_STATUS_OK) return order;
    collection_sort_stop(s, status);
    return 0;
}

/* A comparer without a consistent order can run a scan off the keys. */
static int collection_sort_inside(collection_sorter *s, ptrdiff_t index)
{
    if (s->stopped) return 0;
    if (index >= 0 && index < s->count) return 1;
    s->bogus = 1;
    collection_sort_stop(s, XXEMUL_STATUS_OK);
    return 0;
}

static void collection_sort_swap(collection_sorter *s, ptrdiff_t a, ptrdiff_t b)
{
    xxemul_dotnet_value key = s->keys[a];
    s->keys[a] = s->keys[b];
    s->keys[b] = key;
    if (s->order) {
        size_t item = s->order[a];
        s->order[a] = s->order[b];
        s->order[b] = item;
    }
}

static void collection_sort_swap_greater(collection_sorter *s, ptrdiff_t a, ptrdiff_t b)
{
    if (a != b && collection_sort_order(s, s->keys[a], s->keys[b]) > 0) collection_sort_swap(s, a, b);
}

static int collection_sort_below(collection_sorter *s, ptrdiff_t index)
{
    return s->natural ? collection_sort_order(s, s->held, s->keys[index]) > 0 :
                        collection_sort_order(s, s->keys[index], s->held) < 0;
}

static void collection_sort_down_heap(collection_sorter *s, ptrdiff_t i, ptrdiff_t n, ptrdiff_t lo)
{
    xxemul_dotnet_value *keys = s->keys;
    size_t item = s->order ? s->order[lo + i - 1] : 0;
    s->held = keys[lo + i - 1];
    while (i <= n / 2 && !s->stopped) {
        ptrdiff_t child = 2 * i;
        if (child < n && collection_sort_order(s, keys[lo + child - 1], keys[lo + child]) < 0) ++child;
        if (s->natural ? collection_sort_order(s, keys[lo + child - 1], s->held) < 0 :
                         !(collection_sort_order(s, s->held, keys[lo + child - 1]) < 0)) break;
        keys[lo + i - 1] = keys[lo + child - 1];
        if (s->order) s->order[lo + i - 1] = s->order[lo + child - 1];
        i = child;
    }
    keys[lo + i - 1] = s->held;
    if (s->order) s->order[lo + i - 1] = item;
}

static void collection_sort_heap(collection_sorter *s, ptrdiff_t lo, ptrdiff_t hi)
{
    ptrdiff_t n = hi - lo + 1, i;
    for (i = n / 2; i >= 1 && !s->stopped; --i) collection_sort_down_heap(s, i, n, lo);
    for (i = n; i > 1 && !s->stopped; --i) {
        collection_sort_swap(s, lo, lo + i - 1);
        collection_sort_down_heap(s, 1, i - 1, lo);
    }
}

static void collection_sort_insertion(collection_sorter *s, ptrdiff_t lo, ptrdiff_t hi)
{
    xxemul_dotnet_value *keys = s->keys;
    ptrdiff_t i, j;
    for (i = lo; i < hi && !s->stopped; ++i) {
        size_t item = s->order ? s->order[i + 1] : 0;
        j = i;
        s->held = keys[i + 1];
        while (j >= lo && collection_sort_order(s, s->held, keys[j]) < 0) {
            keys[j + 1] = keys[j];
            if (s->order) s->order[j + 1] = s->order[j];
            --j;
        }
        keys[j + 1] = s->held;
        if (s->order) s->order[j + 1] = item;
    }
}

static void collection_sort_intro(collection_sorter *s, ptrdiff_t lo, ptrdiff_t hi, int depth)
{
    xxemul_dotnet_value *keys = s->keys;
    while (hi > lo && !s->stopped) {
        ptrdiff_t size = hi - lo + 1, middle, left, right;
        if (size <= 16) {
            if (size == 2) collection_sort_swap_greater(s, lo, hi);
            else if (size == 3) {
                collection_sort_swap_greater(s, lo, hi - 1);
                collection_sort_swap_greater(s, lo, hi);
                collection_sort_swap_greater(s, hi - 1, hi);
            } else collection_sort_insertion(s, lo, hi);
            return;
        }
        if (!depth) {
            collection_sort_heap(s, lo, hi);
            return;
        }
        --depth;
        middle = lo + (hi - lo) / 2;
        collection_sort_swap_greater(s, lo, middle);
        collection_sort_swap_greater(s, lo, hi);
        collection_sort_swap_greater(s, middle, hi);
        s->held = keys[middle];
        collection_sort_swap(s, middle, hi - 1);
        left = lo;
        right = hi - 1;
        while (left < right) {
            if (s->natural && s->held.kind == XXEMUL_DOTNET_VALUE_OBJECT && !s->held.bits) {
                while (left < hi - 1 && keys[++left].kind == XXEMUL_DOTNET_VALUE_OBJECT && !keys[left].bits) {}
                while (right > lo && (keys[--right].kind != XXEMUL_DOTNET_VALUE_OBJECT || keys[right].bits)) {}
            } else {
                while (collection_sort_inside(s, ++left) && collection_sort_below(s, left)) {}
                while (collection_sort_inside(s, --right) && collection_sort_order(s, s->held, keys[right]) < 0) {}
            }
            if (s->stopped) return;
            if (left >= right) break;
            collection_sort_swap(s, left, right);
        }
        collection_sort_swap(s, left, hi - 1);
        collection_sort_intro(s, left + 1, hi, depth);
        hi = left - 1;
    }
}

static void collection_sort_quick(collection_sorter *s, ptrdiff_t left, ptrdiff_t right, int depth)
{
    do {
        ptrdiff_t i = left, j = right, middle = i + ((j - i) >> 1);
        if (s->stopped) return;
        if (!depth) {
            collection_sort_heap(s, left, right);
            return;
        }
        collection_sort_swap_greater(s, i, middle);
        collection_sort_swap_greater(s, i, j);
        collection_sort_swap_greater(s, middle, j);
        s->held = s->keys[middle];
        do {
            while (collection_sort_inside(s, i) && collection_sort_below(s, i)) ++i;
            while (collection_sort_inside(s, j) && collection_sort_order(s, s->held, s->keys[j]) < 0) --j;
            if (s->stopped) return;
            if (i > j) break;
            if (i < j) collection_sort_swap(s, i, j);
            ++i;
            --j;
        } while (i <= j);
        --depth;
        if (j - left <= right - i) {
            if (left < j) collection_sort_quick(s, left, j, depth);
            left = i;
        } else {
            if (i < right) collection_sort_quick(s, i, right, depth);
            right = j;
        }
    } while (left < right);
}

/* The CLR reports an exception of a comparison as the inner exception. */
static xxemul_status collection_compare_failed(xxemul_dotnet_vm *vm, xxemul_status status)
{
    static const char message[] = "Failed to compare two elements in the array.";
    uint32_t inner = xxemul_dotnet_vm_exception(vm), wrapper = 0, text = 0;
    if (status != XXEMUL_STATUS_ADDRESS_FAULT || !inner) return status;
    status = xxemul_dotnet_vm_new_object(vm, "System.InvalidOperationException", &wrapper);
    if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_string(vm, message, sizeof(message) - 1, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_set_exception(vm, wrapper, text, inner);
    return xxemul_dotnet_vm_raise(vm, wrapper);
}

/* storage: the length of the array that holds the keys (a list's capacity).
 * generic: not Array.Sort(Array), which compares through a comparer only.
 * The runtime does not sort numbers itself with items of another type: generic is then negative. */
static xxemul_status collection_sort(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                      uint32_t comparison, uint32_t comparer, size_t storage, int generic, size_t *order)
{
    size_t bytes = c->count * sizeof(*c->items);
    const xxemul_dotnet_type *element = c->type->arguments;
    const bcl_object *record = comparer ? lookup(h, vm, comparer) : NULL;
    uint8_t primitive = collection_primitive(element);
    int modern = bcl_target_framework(h) >= 405, depth, numbers = 0;
    collection_sorter s = {.h = h, .vm = vm, .c = c, .count = (ptrdiff_t)c->count, .comparison = comparison,
                           .comparer = comparer, .version = c->version, .order = order};
    bcl_root root = {.values = {&s.held}, .count = c->count, .stride = sizeof(*s.keys)};
    ptrdiff_t first = 0;
    unsigned scope;
    xxemul_status status;
    if (c->count < 2) {
        ++c->version;
        return XXEMUL_STATUS_OK;
    }
    s.keys = host_alloc(h, bytes);
    if (!s.keys) return XXEMUL_STATUS_LIMIT_REACHED;
    memcpy(s.keys, c->items, bytes);
    if (!comparison && (!comparer || (record && record->kind == BCL_COMPARER && !record->codec))) {
        /* Numbers are sorted by the runtime itself, for every framework
         * the same: NaN first, and the depth by the count of the numbers. */
        if (primitive && generic >= 0) {
            ptrdiff_t i;
            for (i = 0; (primitive == 12 || primitive == 13) && i < s.count; ++i) {
                double number;
                memcpy(&number, &s.keys[i].bits, sizeof(number));
                if (isnan(number)) collection_sort_swap(&s, first++, i);
            }
            storage = (size_t)(s.count - first);
            numbers = 1;
        } else s.natural = (generic & 1) && !collection_nullable(element);
    }
    for (depth = 0; (modern || numbers) && storage >= 1; storage /= 2) depth += 2;
    if (!depth) depth = 32;
    /* The comparisons can collect: the keys are the only copies. */
    root.span = s.keys;
    host_root(h, vm, &root);
    scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
    if (modern || numbers) collection_sort_intro(&s, first, s.count - 1, depth);
    else if (first < s.count - 1) collection_sort_quick(&s, first, s.count - 1, depth);
    xxemul_dotnet_vm_collect_callbacks(vm, scope);
    host_unroot(h, &root);
    status = s.status;
    if (!s.stopped) {
        memcpy(c->items, s.keys, bytes);
        ++c->version;
    } else if (s.bogus) {
        /* Before 4.5 the CLR leaves the keys as they are and says nothing. */
        status = modern ? xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Unable to sort because the comparer returned inconsistent results.", NULL) : XXEMUL_STATUS_OK;
    } else if (!s.modified) status = collection_compare_failed(vm, status);
    host_free(h, s.keys, bytes);
    return status;
}

static xxemul_status collection_predicate(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                           const char *name, xxemul_dotnet_value action, xxemul_dotnet_value *result)
{
    /* As List<T> in the CLR: the delegate may change the list. Exists scans
     * the count it started with, Find and FindAll the current one and read
     * the element again after the call; only ForEach checks for a change,
     * and only for programs built for .NET Framework 4.5 or later. */
    uint32_t i, version = c->version, limit = c->count;
    int each = !strcmp(name, "ForEach"), find = !strcmp(name, "Find"), all = !strcmp(name, "FindAll");
    int exists = !each && !find && !all, found = 0, checked = each && bcl_target_framework(h) >= 405;
    bcl_object *record = NULL;
    uint32_t created = 0;
    bcl_root root = {.reference = &created};
    unsigned scope;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!action.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "match");
    if (all) {
        status = new_host_object(h, vm, c->type->name, BCL_COLLECTION, &record);
        if (status != XXEMUL_STATUS_OK) return status;
        record->collection = host_alloc(h, sizeof(*record->collection));
        if (!record->collection) return XXEMUL_STATUS_LIMIT_REACHED;
        record->collection->kind = COLLECTION_LIST;
        record->collection->type = c->type;
        created = record->reference;
    }
    /* The delegate can collect: the new list is not referenced yet. */
    host_root(h, vm, &root);
    scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
    *result = find ? xxemul_dotnet_vm_default_value(vm, c->type->arguments) : value(XXEMUL_DOTNET_VALUE_VOID, 0);
    for (i = 0; exists ? i < limit : i < c->count; ++i) {
        xxemul_dotnet_value matched, item;
        if (checked && version != c->version) break;
        if (i >= c->capacity) {
            status = xxemul_dotnet_vm_raise_type(vm, "System.IndexOutOfRangeException");
            break;
        }
        /* A slot past the count is in the array and holds the default value. */
        item = i < c->count ? c->items[i] : xxemul_dotnet_vm_default_value(vm, c->type->arguments);
        status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)action.bits, &item, 1, &matched);
        if (status != XXEMUL_STATUS_OK) break;
        if (each || !matched.bits) continue;
        found = 1;
        if (exists) break;
        item = i < c->count ? c->items[i] : xxemul_dotnet_vm_default_value(vm, c->type->arguments);
        if (find) {
            *result = item;
            break;
        }
        status = collection_append(h, record->collection, item);
        if (status != XXEMUL_STATUS_OK) break;
    }
    if (status == XXEMUL_STATUS_OK && checked && version != c->version)
        status = xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "Collection was modified; enumeration operation may not execute.", NULL);
    xxemul_dotnet_vm_collect_callbacks(vm, scope);
    host_unroot(h, &root);
    if (status != XXEMUL_STATUS_OK) return status;
    if (all) *result = object_value(record->reference);
    else if (exists) *result = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)found);
    return XXEMUL_STATUS_OK;
}

/* The managed scheduler is cooperative. A lookup and its update run as a
 * single operation until a managed comparer or factory is called. A factory
 * can re-enter this dictionary, so always recheck the version afterwards. */
static xxemul_status collection_concurrent(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                           const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                           size_t count, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_signature *sig = &((const xxemul_dotnet_method *)m)->signature;
    int add = count == 3 && !strcmp(m->name, "TryAdd");
    int remove = count == 3 && !strcmp(m->name, "TryRemove");
    int update = count == 4 && !strcmp(m->name, "TryUpdate");
    int get = count == 3 && !strcmp(m->name, "GetOrAdd");
    int upsert = count == 4 && !strcmp(m->name, "AddOrUpdate");
    int factory = (get || upsert) && collection_type_is(sig->parameters[1].name, "System.Func`2");
    unsigned attempt;
    if (count == 1 && !strcmp(m->name, "get_IsEmpty")) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, !c->count);
        return XXEMUL_STATUS_OK;
    }
    if (!add && !remove && !update && !get && !upsert) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((factory && !a[2].bits) || (upsert && !a[3].bits))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL,
                                             get ? "valueFactory" : factory && !a[2].bits ? "addValueFactory" : "updateValueFactory");
    for (attempt = 0; attempt < COLLECTION_RESTARTS; ++attempt) {
        uint32_t hash, *link, version;
        bcl_collection_entry *entry;
        xxemul_dotnet_value next = a[2];
        xxemul_status status = collection_find(h, vm, c, a[1], &hash, &link);
        if (status != XXEMUL_STATUS_OK) return status;
        entry = link && *link ? c->entries + *link - 1 : NULL;
        version = c->version;
        if (remove) {
            xxemul_dotnet_value item = entry ? entry->value : xxemul_dotnet_vm_default_value(vm, c->type->arguments + 1);
            status = xxemul_dotnet_vm_write_reference(vm, a[2], item);
            if (status != XXEMUL_STATUS_OK) return status;
            *result = value(XXEMUL_DOTNET_VALUE_I4, entry != NULL);
            if (entry) collection_remove(c, link);
            return XXEMUL_STATUS_OK;
        }
        if (entry && get) {
            *result = entry->value;
            return XXEMUL_STATUS_OK;
        }
        if ((entry && add) || (!entry && update)) {
            *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
            return XXEMUL_STATUS_OK;
        }
        if (update) {
            int equal;
            status = collection_equal(vm, c->type->arguments + 1, entry->value, a[3], &equal);
            if (status != XXEMUL_STATUS_OK) return status;
            if (version != c->version) continue;
            if (!equal) {
                *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
                return XXEMUL_STATUS_OK;
            }
        }
        if ((entry && upsert) || (!entry && factory)) {
            xxemul_dotnet_value args[2] = {a[1], entry ? entry->value : object_value(0)};
            status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)a[entry ? 3 : 2].bits, args, entry ? 2 : 1, &next);
            if (status != XXEMUL_STATUS_OK) return status;
            if (version != c->version) continue;
        }
        if (entry) {
            entry->value = next;
            ++c->version;
        } else {
            status = collection_insert(h, c, hash, a[1], next);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        *result = (get || upsert) ? next : value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
}

static xxemul_status collection_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *record,
                                     const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                     xxemul_dotnet_value *result);
static xxemul_status collection_copy_to(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, unsigned view,
                                        uint32_t readonly, int untyped, xxemul_dotnet_value array, xxemul_dotnet_value index);
static xxemul_status collection_more(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, const xxemul_dotnet_method_info *m,
                                     const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out, int *handled);

static xxemul_status collection_readonly_create(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                                 const xxemul_dotnet_value *a, size_t count)
{
    bcl_object *record, *source;
    uint32_t reference;
    if (count != 2 || a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "list");
    reference = (uint32_t)a[1].bits;
    source = lookup(h, vm, reference);
    if (source && source->kind == BCL_COLLECTION_VIEW && source->channel == COLLECTION_READONLY) {
        reference = source->source;
        source = lookup(h, vm, reference);
    }
    record = attach(h, vm, (uint32_t)a[0].bits, BCL_COLLECTION_VIEW);
    if (!record) return XXEMUL_STATUS_LIMIT_REACHED;
    record->source = reference;
    record->channel = COLLECTION_READONLY;
    return XXEMUL_STATUS_OK;
}

/* ReadOnlyCollection<T> over an IList<T> of the program. */
static xxemul_status collection_readonly_guest(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *record,
                                               const char *name, const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result)
{
    static const struct { const char *name, *interface, *parameters, *returns; } calls[] = {
        {"get_Count", "ICollection", "", "System.Int32"}, {"get_Item", "IList", "System.Int32", "!"}, {"Contains", "ICollection", "!", "System.Boolean"},
        {"IndexOf", "IList", "!", "System.Int32"}, {"CopyTo", "ICollection", "![],System.Int32", "System.Void"},
        {"GetEnumerator", "IEnumerable", "", "System.Collections.Generic.IEnumerator`1<!>"}};
    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, xxemul_dotnet_vm_object_type(vm, record->reference)), *interface;
    char shape[96], list[64], *signature;
    const char *part;
    xxemul_dotnet_value passed[4];
    size_t i, length = 0, room;
    int handled = 0;
    xxemul_status status;
    if (!type || count > 4) return XXEMUL_STATUS_INVALID_IMAGE;
    for (i = 0; i < sizeof(calls) / sizeof(*calls) && strcmp(calls[i].name, name); ++i) {}
    if (i == sizeof(calls) / sizeof(*calls)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    snprintf(list, sizeof(list), "System.Collections.Generic.%s`1", calls[i].interface);
    status = xxemul_dotnet_vm_construct_type(vm, list, 18, type->arguments, 1, &interface);
    if (status != XXEMUL_STATUS_OK) return status;
    snprintf(shape, sizeof(shape), "(%s)%s", calls[i].parameters, calls[i].returns);
    room = sizeof(shape) + 2 * strlen(type->arguments->name);
    signature = malloc(room);
    if (!signature) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (part = shape; *part; ++part) {
        if (*part == '!') {
            memcpy(signature + length, type->arguments->name, strlen(type->arguments->name));
            length += strlen(type->arguments->name);
        } else signature[length++] = *part;
    }
    signature[length] = 0;
    memcpy(passed, a, count * sizeof(*passed));
    passed[0] = object_value(record->source);
    status = xxemul_dotnet_vm_interface_guest(vm, interface->name, name, signature, passed, count, result, &handled);
    free(signature);
    if (status == XXEMUL_STATUS_OK && !handled)
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ReadOnlyCollection requires a supported IList backing object");
    return status;
}

static xxemul_status collection_readonly_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *record,
                                               const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                               size_t count, xxemul_dotnet_value *result)
{
    const char *name = m->name;
    bcl_object *source = lookup(h, vm, record->source);
    size_t room;
    if (count == 1 && (!strcmp(name, "get_IsReadOnly") || !strcmp(name, "get_IsFixedSize"))) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "Add") || !strcmp(name, "set_Item") || !strcmp(name, "Clear") ||
        !strcmp(name, "Insert") || !strcmp(name, "Remove") || !strcmp(name, "RemoveAt"))
        return xxemul_dotnet_vm_raise_detail(vm, "System.NotSupportedException", "Collection is read-only.", NULL);
    if (count == 1 && !strcmp(name, "get_Items")) {
        *result = object_value(record->source);
        return XXEMUL_STATUS_OK;
    }
    if (count == 3 && !strcmp(name, "CopyTo") && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        (source ? source->kind == BCL_COLLECTION && source->collection :
                  xxemul_dotnet_vm_array_length(vm, record->source, &room) == XXEMUL_STATUS_OK))
        return collection_copy_to(h, vm, source ? source->collection : NULL, 0, source ? record->reference : record->source,
                                  !strcmp(m->type_name, "System.Collections.ICollection"), a[1], a[2]);
    if (source && (source->kind == BCL_COLLECTION || source->kind == BCL_COLLECTION_VIEW))
        return collection_call(h, vm, source, m, a, count, result);
    {
        const char *type_name = xxemul_dotnet_vm_object_type(vm, record->reference);
        const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, type_name);
        size_t length, index;
        xxemul_status status;
        if (!type) return XXEMUL_STATUS_INVALID_IMAGE;
        if (xxemul_dotnet_vm_array_length(vm, record->source, &length) != XXEMUL_STATUS_OK)
            return collection_readonly_guest(h, vm, record, name, a, count, result);
        if (count == 1 && !strcmp(name, "get_Count")) {
            *result = value(XXEMUL_DOTNET_VALUE_I4, length);
            return XXEMUL_STATUS_OK;
        }
        if (count == 1 && !strcmp(name, "GetEnumerator"))
            return linq_new_enumerator(h, vm, record->source, type->arguments, result);
        if (count == 2 && !strcmp(name, "get_Item")) {
            int64_t offset;
            if (!integer(a[1], &offset) || offset < 0 || (uint64_t)offset >= length)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    "Index was out of range. Must be non-negative and less than the size of the collection.", "index");
            return xxemul_dotnet_vm_array_get(vm, record->source, (size_t)offset, result);
        }
        if (count == 2 && (!strcmp(name, "Contains") || !strcmp(name, "IndexOf"))) {
            for (index = 0; index < length; ++index) {
                xxemul_dotnet_value item;
                int equal = 0;
                status = xxemul_dotnet_vm_array_get(vm, record->source, index, &item);
                if (status == XXEMUL_STATUS_OK) status = collection_equal(vm, type->arguments, item, a[1], &equal);
                if (status != XXEMUL_STATUS_OK) return status;
                if (equal) break;
            }
            *result = value(XXEMUL_DOTNET_VALUE_I4, !strcmp(name, "Contains") ? (uint32_t)(index < length) :
                                                                                 index < length ? (uint32_t)index : UINT32_MAX);
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* Convert a boxed System.Object argument of a non-generic interface to the
 * closed element type. No match means the CLR's ArgumentException. */
static xxemul_status collection_typed_item(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                           xxemul_dotnet_value input, xxemul_dotnet_value *item, int *match)
{
    const char *name;
    *match = 0;
    *item = input;
    if (input.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
    if (xxemul_dotnet_vm_default_value(vm, type).kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        *match = !input.bits || xxemul_dotnet_vm_object_is(vm, (uint32_t)input.bits, type->name) == 1;
        return XXEMUL_STATUS_OK;
    }
    name = input.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)input.bits) : NULL;
    if (!name || strcmp(name, type->name) || collection_nullable(type)) return XXEMUL_STATUS_OK;
    *match = xxemul_dotnet_vm_unbox(vm, (uint32_t)input.bits, item) == XXEMUL_STATUS_OK &&
             item->kind != XXEMUL_DOTNET_VALUE_OBJECT;
    return XXEMUL_STATUS_OK;
}

/* System.Collections.IList and IDictionary on a closed generic collection. */
static xxemul_status collection_wrong_type(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value item,
                                           const xxemul_dotnet_type *wanted, const char *parameter)
{
    char *text, *message;
    size_t length, size;
    xxemul_status status;
    if (item.kind != XXEMUL_DOTNET_VALUE_OBJECT || !item.bits)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", parameter);
    status = stringify(h, vm, item, &text, &length);
    if (status != XXEMUL_STATUS_OK) return status;
    size = length + strlen(wanted->name) + 96;
    message = host_alloc(h, size);
    if (message) {
        snprintf(message, size, "The value \"%.*s\" is not of type \"%s\" and cannot be used in this generic collection.",
                 (int)length, text, wanted->name);
        status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, parameter);
        host_free(h, message, size);
    } else status = XXEMUL_STATUS_LIMIT_REACHED;
    host_free(h, text, length + 1);
    return status;
}

static xxemul_status collection_untyped_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c,
                                             const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                             xxemul_dotnet_value *result, int *handled)
{
    const char *name = m->name;
    int dictionary = !strcmp(m->type_name, "System.Collections.IDictionary"), map = collection_map(c);
    int add = !strcmp(name, "Add"), set = !strcmp(name, "set_Item"), get = !strcmp(name, "get_Item");
    int insert = !strcmp(name, "Insert"), remove = !strcmp(name, "Remove"), contains = !strcmp(name, "Contains");
    int index_of = !strcmp(name, "IndexOf"), match = 1, stores;
    const xxemul_dotnet_type *element = c->type->arguments + (map ? 1 : 0);
    xxemul_dotnet_value b[3];
    xxemul_status status = XXEMUL_STATUS_OK;
    *handled = 0;
    if (count < 2 || count > 3 || (dictionary ? !map : c->kind != COLLECTION_LIST) ||
        (strcmp(m->type_name, "System.Collections.IList") && !dictionary)) return XXEMUL_STATUS_OK;
    if (dictionary ? !((count == 3 && (add || set)) || (count == 2 && (get || remove || contains))) :
                     !((count == 3 && (set || insert)) || (count == 2 && (add || get || remove || contains || index_of))))
        return XXEMUL_STATUS_OK;
    *handled = 1;
    memcpy(b, a, count * sizeof(*b));
    stores = add || set || insert;
    if (dictionary) status = collection_typed_item(vm, c->type->arguments, a[1], &b[1], &match);
    else if (count == 2 && !get) status = collection_typed_item(vm, element, a[1], &b[1], &match);
    if (status == XXEMUL_STATUS_OK && match && count == 3) status = collection_typed_item(vm, element, a[2], &b[2], &match);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!match) {
        if (stores) {
            int key_match = 1;
            xxemul_dotnet_value ignored;
            if (dictionary) status = collection_typed_item(vm, c->type->arguments, a[1], &ignored, &key_match);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!key_match) return collection_wrong_type(h, vm, a[1], c->type->arguments, "key");
            return collection_wrong_type(h, vm, a[count - 1], element, set && !dictionary ? "value" : dictionary ? "value" : "item");
        }
        *result = get ? object_value(0) : value(index_of ? XXEMUL_DOTNET_VALUE_I4 : remove ? XXEMUL_DOTNET_VALUE_VOID : XXEMUL_DOTNET_VALUE_I4,
                                                index_of ? UINT32_MAX : 0);
        return XXEMUL_STATUS_OK;
    }
    if (dictionary) {
        if (get) {
            status = collection_map_call(h, vm, c, "ContainsKey", b, 2, result);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!result->bits) {
                *result = object_value(0);
                return XXEMUL_STATUS_OK;
            }
        }
        status = collection_map_call(h, vm, c, contains ? "ContainsKey" : name, b, count, result);
    } else status = collection_vector_call(h, vm, c, name, b, count, result);
    if (status != XXEMUL_STATUS_OK) return status;
    if (get) return collection_box(vm, element, result);
    if (add && !dictionary) *result = value(XXEMUL_DOTNET_VALUE_I4, c->count - 1);
    else if (stores || remove) *result = value(XXEMUL_DOTNET_VALUE_VOID, 0);
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *record,
                                     const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                     xxemul_dotnet_value *result)
{
    const char *name = m->name;
    const char *return_name;
    unsigned view = record->kind == BCL_COLLECTION_VIEW ? record->channel : 0;
    bcl_collection *c;
    xxemul_status range_status;
    if (view == COLLECTION_READONLY) return collection_readonly_call(h, vm, record, m, a, count, result);
    if (view) record = lookup(h, vm, record->source);
    if (!record || !(c = record->collection)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!view && !strncmp(m->type_name, "System.Collections.I", 20)) {
        int handled;
        xxemul_status status = collection_untyped_call(h, vm, c, m, a, count, result, &handled);
        if (status != XXEMUL_STATUS_OK || handled) return status;
    }
    if (!view && collection_type_is(m->type_name, "System.Collections.Concurrent.ConcurrentDictionary`2")) {
        xxemul_status status = collection_concurrent(h, vm, c, m, a, count, result);
        if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
    }
    if (!view && c->kind == COLLECTION_LIST &&
        ((count == 2 && !strcmp(name, "get_Item")) || (count == 3 && !strcmp(name, "set_Item"))))
        return collection_vector_call(h, vm, c, name, a, count, result);
    if (!view && c->kind == COLLECTION_DICTIONARY && count == 2 && !strcmp(name, "get_Item"))
        return collection_map_call(h, vm, c, name, a, count, result);
    if (c->range_source) {
        range_status = collection_range_update(h, vm, c);
        if (range_status != XXEMUL_STATUS_OK) return range_status;
    }
    return_name = strrchr(m->signature, ')');
    if (!return_name) return XXEMUL_STATUS_INVALID_IMAGE;
    ++return_name;
    if (count == 1 && !strcmp(name, "get_Count")) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, c->count);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "get_IsReadOnly")) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, view != 0 && view != COLLECTION_REVERSED);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && (!strcmp(name, "get_IsFixedSize") || !strcmp(name, "get_IsSynchronized"))) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "get_SyncRoot")) {
        *result = a[0];
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "GetEnumerator"))
        return collection_new_enumerator(h, vm, record->reference, c, view, return_name, result);
    if (count == 1 && !strcmp(name, "ToArray")) return collection_array(h, vm, c, view, result);
    if (!view) {
        int handled;
        range_status = collection_more(h, vm, c, m, a, count, result, &handled);
        if (range_status != XXEMUL_STATUS_OK || handled) return range_status;
    }
    if (count == 3 && !strcmp(name, "CopyTo") && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT)
        return collection_copy_to(h, vm, c, view, 0, !strcmp(m->type_name, "System.Collections.ICollection"), a[1], a[2]);
    if (view) {
        if ((view == COLLECTION_KEYS || view == COLLECTION_VALUES) &&
            (!strcmp(name, "Add") || !strcmp(name, "Clear") || !strcmp(name, "Remove") ||
             !strcmp(name, "set_Item") || !strcmp(name, "Insert") || !strcmp(name, "RemoveAt")))
            return xxemul_dotnet_vm_raise_detail(vm, "System.NotSupportedException",
                c->kind == COLLECTION_SORTED_LIST ?
                    "This operation is not supported on SortedList nested types because they require modifying the original SortedList." :
                view == COLLECTION_KEYS ? "Mutating a key collection derived from a dictionary is not allowed." :
                                          "Mutating a value collection derived from a dictionary is not allowed.", NULL);
        if (c->kind == COLLECTION_SORTED_LIST && count == 2 && !strcmp(name, "get_Item")) {
            int64_t index;
            if (!integer(a[1], &index) || index < 0 || index >= c->count)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Index was out of range. Must be non-negative and less than the size of the collection.", "index");
            *result = view == COLLECTION_KEYS ? c->entries[index].key : c->entries[index].value;
            return XXEMUL_STATUS_OK;
        }
        if (c->kind == COLLECTION_SORTED_LIST && count == 2 && !strcmp(name, "IndexOf"))
            return collection_map_call(h, vm, c, view == COLLECTION_KEYS ? "IndexOfKey" : "IndexOfValue", a, count, result);
        if (count == 2 && !strcmp(name, "Contains"))
            return collection_map_call(h, vm, c, view == COLLECTION_KEYS ? "ContainsKey" : "ContainsValue", a, count, result);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (c->kind == COLLECTION_LINKED_LIST)
        return collection_linked_call(h, vm, c, name, return_name, a, count, result);
    if (count == 1 && !strcmp(name, "Clear")) {
        collection_clear_entries(h, vm, c);
        return XXEMUL_STATUS_OK;
    }
    if (c->kind == COLLECTION_SORTED_LIST && count == 1 && (!strcmp(name, "get_Keys") || !strcmp(name, "get_Values"))) {
        const xxemul_dotnet_type *list;
        xxemul_status status = xxemul_dotnet_vm_construct_type(vm, name[4] == 'K' ? "System.Collections.Generic.SortedList`2+KeyList" :
                                                               "System.Collections.Generic.SortedList`2+ValueList", 18, c->type->arguments, 2, &list);
        if (status != XXEMUL_STATUS_OK) return status;
        return collection_view(h, vm, record, list->name, name[4] == 'K' ? COLLECTION_KEYS : COLLECTION_VALUES, result);
    }
    if (collection_map(c) && count == 1 && (!strcmp(name, "get_Keys") || !strcmp(name, "get_Values")))
        return collection_view(h, vm, record, return_name, !strcmp(name, "get_Keys") ? COLLECTION_KEYS : COLLECTION_VALUES, result);
    if (collection_associative(c) && count == 1 && !strcmp(name, "get_Comparer")) {
        const xxemul_dotnet_type *type;
        const char *comparer_type = collection_sorted(c) ? "System.Collections.Generic.Comparer`1" :
                                                         "System.Collections.Generic.EqualityComparer`1";
        xxemul_status status;
        if (c->comparer) {
            *result = object_value(c->comparer);
            return XXEMUL_STATUS_OK;
        }
        status = xxemul_dotnet_vm_construct_type(vm, comparer_type, 18, c->type->arguments, 1, &type);
        return status == XXEMUL_STATUS_OK ? collection_default_comparer(h, vm, type, result) : status;
    }
    if (c->kind == COLLECTION_SORTED_SET && count == 1) {
        if (!strcmp(name, "get_Min") || !strcmp(name, "get_Max")) {
            *result = c->count ? c->entries[!strcmp(name, "get_Min") ? 0 : c->count - 1].key :
                                 xxemul_dotnet_vm_default_value(vm, c->type->arguments);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "Reverse"))
            return collection_view(h, vm, record, return_name, COLLECTION_REVERSED, result);
    }
    if (c->kind == COLLECTION_SORTED_SET && count == 3 && !strcmp(name, "GetViewBetween"))
        return collection_range_create(h, vm, c, a[1], a[2], result);
    if (count == 2 && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        (c->kind == COLLECTION_SET || c->kind == COLLECTION_SORTED_SET)) {
        collection_set_op operation = collection_set_operation(name);
        if (operation != SET_NONE) return collection_set_call(h, vm, c, operation, (uint32_t)a[1].bits, result);
    }
    if (count == 2 && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT && c->kind == COLLECTION_LIST && !strcmp(name, "AddRange")) {
        uint32_t before = c->version;
        unsigned scope;
        xxemul_status status = collection_list_room(h, vm, c, (uint32_t)a[1].bits, 0);
        if (status != XXEMUL_STATUS_OK) return status;
        scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
        status = collection_append_sequence(h, vm, c, (uint32_t)a[1].bits);
        xxemul_dotnet_vm_collect_callbacks(vm, scope);
        if (status == XXEMUL_STATUS_OK && c->kind == COLLECTION_LIST && c->version == before) ++c->version;
        return status;
    }
    if (c->kind == COLLECTION_LIST && count == 1 && !strcmp(name, "Reverse")) {
        uint32_t i;
        for (i = 0; i < c->count / 2; ++i) {
            uint32_t j = c->count - i - 1;
            xxemul_dotnet_value item = c->items[i];
            c->items[i] = c->items[j];
            c->items[j] = item;
        }
        ++c->version;
        return XXEMUL_STATUS_OK;
    }
    if (c->kind == COLLECTION_LIST && count == 1 && !strcmp(name, "AsReadOnly"))
        return collection_view(h, vm, record, return_name, COLLECTION_READONLY, result);
    if (c->kind == COLLECTION_LIST && !strcmp(name, "Sort")) {
        if (count == 1) return collection_sort(h, vm, c, 0, 0, c->capacity, 1, NULL);
        if (count == 2 && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
            if (strstr(m->signature, "(System.Comparison`1<")) {
                if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "match");
                return collection_sort(h, vm, c, (uint32_t)a[1].bits, 0, c->capacity, 1, NULL);
            }
            if (strstr(m->signature, "(System.Collections.Generic.IComparer`1<")) {
                return collection_sort(h, vm, c, 0, (uint32_t)a[1].bits, c->capacity, 1, NULL);
            }
        }
    }
    if (c->kind == COLLECTION_LIST && count == 2 && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        (!strcmp(name, "Find") || !strcmp(name, "FindAll") || !strcmp(name, "Exists") || !strcmp(name, "ForEach")))
        return collection_predicate(h, vm, c, name, a[1], result);
    if (collection_map(c) && count == 2 && a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT &&
        collection_type_is(m->type_name, "System.Collections.Generic.ICollection`1") &&
        (!strcmp(name, "Add") || !strcmp(name, "Contains") || !strcmp(name, "Remove"))) {
        /* ICollection<KeyValuePair<,>>: the value has to be the same as well. */
        const xxemul_dotnet_type *pair;
        xxemul_dotnet_value b[3], stored, held = a[1];
        xxemul_dotnet_root root;
        int equal;
        xxemul_status status = collection_element_type(vm, c, 0, &pair);
        b[0] = a[0];
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, pair, &held, pair->arguments, 0, 0, &b[1]);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, pair, &held, pair->arguments + 1, 1, 0, &b[2]);
        if (status != XXEMUL_STATUS_OK) return status;
        if (name[0] == 'A') {
            status = collection_map_call(h, vm, c, name, b, 3, result);
            if (status == XXEMUL_STATUS_OK) *result = value(XXEMUL_DOTNET_VALUE_VOID, 0);
            return status;
        }
        status = collection_map_call(h, vm, c, "ContainsKey", b, 2, result);
        if (status != XXEMUL_STATUS_OK || !result->bits) return status;
        status = collection_map_call(h, vm, c, "get_Item", b, 2, &stored);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, stored);
        status = collection_equal(vm, pair->arguments + 1, stored, b[2], &equal);
        xxemul_dotnet_vm_pop_root(vm, &root);
        if (status != XXEMUL_STATUS_OK) return status;
        if (equal && name[0] == 'R') return collection_map_call(h, vm, c, name, b, 2, result);
        *result = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)equal);
        return XXEMUL_STATUS_OK;
    }
    if (collection_associative(c)) {
        xxemul_status status = collection_map_call(h, vm, c, name, a, count, result);
        if (status == XXEMUL_STATUS_OK && !strcmp(return_name, "System.Void"))
            *result = value(XXEMUL_DOTNET_VALUE_VOID, 0);
        return status;
    }
    return collection_vector_call(h, vm, c, name, a, count, result);
}

static xxemul_status bcl_generic_collection_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                                const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result, int *handled)
{
    const xxemul_dotnet_type *type;
    const char *name = m->type_name;
    bcl_object *record = count && m->has_this && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT ? lookup(h, vm, (uint32_t)a[0].bits) : NULL;
    bcl_collection_kind kind;
    *handled = 1;
    if (record && (record->kind == BCL_COLLECTION || record->kind == BCL_COLLECTION_VIEW) && m->name[0] != '.') {
        xxemul_status status;
        bcl_collection *c = record->kind == BCL_COLLECTION ? record->collection : NULL;
        if (c && c->range_source) {
            /* As in the Framework, these look at the count the view last saw
             * or at its bounds before the view counts its items again. */
            if (count == 1 && !c->count && !strcmp(m->name, "Clear")) return XXEMUL_STATUS_OK;
            if (count == 2 && !c->count && a[1].bits && !strcmp(m->name, "ExceptWith")) return XXEMUL_STATUS_OK;
            if (count == 3 && !strcmp(m->name, "GetViewBetween")) return collection_range_create(h, vm, c, a[1], a[2], result);
            if (count == 2 && (!strcmp(m->name, "Add") || !strcmp(m->name, "Remove"))) {
                int within;
                status = collection_range_contains(h, vm, c, a[1], &within);
                if (status != XXEMUL_STATUS_OK) return status;
                if (!within) {
                    if (m->name[0] == 'A') return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
                    *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
                    return XXEMUL_STATUS_OK;
                }
            }
        }
        status = collection_call(h, vm, record, m, a, count, result);
        /* A range view counts its items again after each call made through it. */
        if (status == XXEMUL_STATUS_OK && (record = lookup(h, vm, (uint32_t)a[0].bits)) != NULL &&
            record->kind == BCL_COLLECTION && record->collection && record->collection->range_source)
            status = collection_range_update(h, vm, record->collection);
        return status;
    }
    type = xxemul_dotnet_vm_closed_type(vm, name);
    kind = type ? collection_kind(name) : COLLECTION_NONE;
    if (type && collection_type_is(name, "System.Collections.ObjectModel.ReadOnlyCollection`1") && !strcmp(m->name, ".ctor"))
        return collection_readonly_create(h, vm, a, count);
    if (type && collection_type_is(name, "System.Collections.Generic.LinkedListNode`1"))
        return collection_linked_node_call(h, vm, record, m, a, count, result);
    if (!strcmp(name, "System.StringComparer") || (record && record->kind == BCL_COMPARER && record->codec && record->codec != COLLECTION_COMPARISON))
        return collection_string_comparer_call(h, vm, record, m, a, count, result);
    if (kind && !strcmp(m->name, ".ctor")) return collection_create(h, vm, type, kind, m, a, count);
    if (record && (record->kind == BCL_COLLECTION || record->kind == BCL_COLLECTION_VIEW)) return collection_call(h, vm, record, m, a, count, result);
    if (type && (collection_type_is(name, "System.Nullable`1") || collection_type_is(name, "System.Collections.Generic.KeyValuePair`2")))
        return collection_struct_call(h, vm, type, m->name, a, count, result);
    if (type && (collection_type_is(name, "System.Collections.Generic.Comparer`1") || collection_type_is(name, "System.Collections.Generic.EqualityComparer`1")))
        return collection_comparer_call(h, vm, type, m, a, count, result);
    if (record && record->kind == BCL_COMPARER) {
        type = xxemul_dotnet_vm_closed_type(vm, xxemul_dotnet_vm_object_type(vm, record->reference));
        return type ? collection_comparer_call(h, vm, type, m, a, count, result) : XXEMUL_STATUS_INVALID_IMAGE;
    }
    if (count == 1 && record && record->kind == BCL_ENUMERATOR && record->codec == 1)
        return collection_enumerator_call(h, vm, m, a[0], record, NULL, result);
    if (count == 1 && (!type || type->element_type != 17) && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT && a[0].bits)
        type = xxemul_dotnet_vm_closed_type(vm, xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits));
    if (count == 1 && type && type->element_type == 17 && collection_type_has(type->name, "+Enumerator"))
        return collection_enumerator_call(h, vm, m, a[0], NULL, type, result);
    *handled = 0;
    return XXEMUL_STATUS_OK;
}
