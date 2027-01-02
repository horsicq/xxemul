/* Copyright (c) 2027 hors<horsicq@gmail.com> */

/* The members of List<T> with a range or a delegate, and the smaller members of the other generic collections. */

static const char list_offset_text[] =
    "Offset and length were out of bounds for the array or count is greater than the number of elements from index to the end of the source collection.";
static const char list_index_text[] = "Index was out of range. Must be non-negative and less than the size of the collection.";

static xxemul_status list_bad_argument(xxemul_dotnet_vm *vm, const char *text, const char *parameter)
{
    return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", text, parameter);
}

/* A part of the list for GetRange, RemoveRange, Reverse and Sort. */
static xxemul_status list_part(xxemul_dotnet_vm *vm, const bcl_collection *c, const xxemul_dotnet_value *a, int64_t *first, int64_t *amount)
{
    if (!integer(a[1], first) || !integer(a[2], amount)) return XXEMUL_STATUS_DECODE_ERROR;
    if (*first < 0 || *amount < 0) return list_bad_argument(vm, "Non-negative number required.", *first < 0 ? "index" : "count");
    if ((int64_t)c->count - *first < *amount) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", list_offset_text, NULL);
    return XXEMUL_STATUS_OK;
}

static xxemul_status list_new(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint32_t capacity, bcl_object **record)
{
    xxemul_status status = new_host_object(h, vm, type->name, BCL_COLLECTION, record);
    if (status != XXEMUL_STATUS_OK) return status;
    (*record)->collection = host_alloc(h, sizeof(*(*record)->collection));
    if (!(*record)->collection) return XXEMUL_STATUS_LIMIT_REACHED;
    (*record)->collection->kind = COLLECTION_LIST;
    (*record)->collection->vm = vm;
    (*record)->collection->type = type;
    (*record)->collection->owner = (*record)->reference;
    return collection_resize(h, (*record)->collection, capacity);
}

static xxemul_status list_find(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, const char *name,
                               const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const int indexed = strstr(name, "Index") != NULL, last = strstr(name, "Last") != NULL, every = !strcmp(name, "TrueForAll");
    const uint32_t match = (uint32_t)a[count - 1].bits;
    int64_t first = last ? (int64_t)c->count - 1 : 0, amount = c->count, i;
    unsigned scope;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (count > 2 && !integer(a[1], &first)) return XXEMUL_STATUS_DECODE_ERROR;
    if (count == 3) amount = last ? first + 1 : (int64_t)c->count - first;
    if (count == 4 && !integer(a[2], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
    if (last && !match) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "match");
    if (indexed) {
        if (last ? c->count ? first < 0 || first >= c->count : first != -1 : first < 0 || first > c->count)
            return list_bad_argument(vm, list_index_text, "startIndex");
        if (amount < 0 || (last ? first - amount + 1 < 0 : amount > (int64_t)c->count - first))
            return list_bad_argument(vm, "Count must be positive and count must refer to a location within the string/array/collection.", "count");
    }
    if (!match) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "match");
    *out = indexed ? value(XXEMUL_DOTNET_VALUE_I4, UINT32_MAX) :
           every ? value(XXEMUL_DOTNET_VALUE_I4, 1) : xxemul_dotnet_vm_default_value(vm, c->type->arguments);
    scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
    for (i = 0; i < amount; ++i) {
        const int64_t at = last ? first - i : first + i;
        xxemul_dotnet_value item, matched;
        /* The delegate can take items away: their places hold the default value. */
        if (at >= c->capacity) {
            status = list_bad_argument(vm, list_index_text, "index");
            break;
        }
        item = at < c->count ? c->items[at] : xxemul_dotnet_vm_default_value(vm, c->type->arguments);
        status = xxemul_dotnet_vm_invoke_delegate(vm, match, &item, 1, &matched);
        if (status != XXEMUL_STATUS_OK) break;
        if (every ? matched.bits != 0 : !matched.bits) continue;
        *out = indexed ? value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)at) : every ? value(XXEMUL_DOTNET_VALUE_I4, 0) :
               at < c->count ? c->items[at] : xxemul_dotnet_vm_default_value(vm, c->type->arguments);
        break;
    }
    xxemul_dotnet_vm_collect_callbacks(vm, scope);
    return status;
}

static xxemul_status list_remove_all(xxemul_dotnet_vm *vm, bcl_collection *c, uint32_t match, xxemul_dotnet_value *out)
{
    uint32_t from, to = 0, before = c->count;
    unsigned scope;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!match) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "match");
    scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
    for (from = 0; from < c->count; ++from) {
        xxemul_dotnet_value matched;
        status = xxemul_dotnet_vm_invoke_delegate(vm, match, &c->items[from], 1, &matched);
        if (status != XXEMUL_STATUS_OK || from >= c->count) break;
        if (!matched.bits) c->items[to++] = c->items[from];
    }
    xxemul_dotnet_vm_collect_callbacks(vm, scope);
    /* An exception leaves the count as it was. */
    if (status != XXEMUL_STATUS_OK) return status;
    if (to != before) {
        c->count = to;
        ++c->version;
    }
    *out = value(XXEMUL_DOTNET_VALUE_I4, before - to);
    return XXEMUL_STATUS_OK;
}

static xxemul_status set_remove_where(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, uint32_t match, xxemul_dotnet_value *out)
{
    bcl_object *taken;
    bcl_root root = {0};
    uint32_t created, i, removed = 0;
    unsigned scope;
    xxemul_status status;
    if (!match) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "match");
    status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.List`1", 18, c->type->arguments, 1, &c->pair_type);
    if (status == XXEMUL_STATUS_OK) status = list_new(h, vm, c->pair_type, 0, &taken);
    if (status != XXEMUL_STATUS_OK) return status;
    created = taken->reference;
    root.reference = &created;
    host_root(h, vm, &root);
    scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
    for (i = 0; status == XXEMUL_STATUS_OK && i < c->used; ++i) {
        xxemul_dotnet_value item, matched;
        if (!c->entries[i].occupied) continue;
        item = c->entries[i].key;
        status = xxemul_dotnet_vm_invoke_delegate(vm, match, &item, 1, &matched);
        if (status == XXEMUL_STATUS_OK && matched.bits) status = collection_append(h, taken->collection, item);
    }
    for (i = 0; status == XXEMUL_STATUS_OK && i < taken->collection->count; ++i) {
        xxemul_dotnet_value b[2] = {{0}}, gone;
        b[1] = taken->collection->items[i];
        status = collection_map_call(h, vm, c, "Remove", b, 2, &gone);
        if (status == XXEMUL_STATUS_OK && gone.bits) ++removed;
    }
    xxemul_dotnet_vm_collect_callbacks(vm, scope);
    host_unroot(h, &root);
    if (status == XXEMUL_STATUS_OK) *out = value(XXEMUL_DOTNET_VALUE_I4, removed);
    return status;
}

static xxemul_status list_range_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, const char *name,
                                     const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                     xxemul_dotnet_value *out, int *handled)
{
    int64_t first = 0, amount = c->count;
    xxemul_status status;
    uint32_t i;
    if (count == 3 && !strcmp(name, "GetRange")) {
        bcl_object *record;
        status = list_part(vm, c, a, &first, &amount);
        if (status == XXEMUL_STATUS_OK) status = list_new(h, vm, c->type, (uint32_t)amount, &record);
        if (status != XXEMUL_STATUS_OK) return status;
        if (amount) memcpy(record->collection->items, c->items + first, (size_t)amount * sizeof(*c->items));
        record->collection->count = (uint32_t)amount;
        *out = object_value(record->reference);
        return XXEMUL_STATUS_OK;
    }
    if (count == 3 && !strcmp(name, "RemoveRange")) {
        status = list_part(vm, c, a, &first, &amount);
        if (status != XXEMUL_STATUS_OK || !amount) return status;
        memmove(c->items + first, c->items + first + amount, (size_t)((int64_t)c->count - first - amount) * sizeof(*c->items));
        c->count -= (uint32_t)amount;
        ++c->version;
        return XXEMUL_STATUS_OK;
    }
    if (count == 3 && !strcmp(name, "Reverse")) {
        status = list_part(vm, c, a, &first, &amount);
        if (status != XXEMUL_STATUS_OK) return status;
        for (i = 0; i < (uint32_t)amount / 2; ++i) {
            xxemul_dotnet_value *low = c->items + first + i, *high = c->items + first + amount - 1 - i, held = *low;
            *low = *high;
            *high = held;
        }
        ++c->version;
        return XXEMUL_STATUS_OK;
    }
    if (count == 4 && !strcmp(name, "Sort")) {
        bcl_collection part = *c;
        status = list_part(vm, c, a, &first, &amount);
        if (status != XXEMUL_STATUS_OK) return status;
        part.items = c->items ? c->items + first : NULL;
        part.count = (uint32_t)amount;
        status = collection_sort(h, vm, &part, 0, (uint32_t)a[3].bits, (size_t)amount, 1, NULL);
        if (status == XXEMUL_STATUS_OK) ++c->version;
        return status;
    }
    if (count == 3 && !strcmp(name, "InsertRange")) {
        bcl_object *record;
        bcl_root root = {0};
        uint32_t created, added;
        unsigned scope;
        if (!a[2].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "collection");
        if (!integer(a[1], &first)) return XXEMUL_STATUS_DECODE_ERROR;
        if (first < 0 || first > c->count) return list_bad_argument(vm, list_index_text, "index");
        status = list_new(h, vm, c->type, 0, &record);
        if (status != XXEMUL_STATUS_OK) return status;
        created = record->reference;
        root.reference = &created;
        host_root(h, vm, &root);
        scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
        status = collection_append_sequence(h, vm, record->collection, (uint32_t)a[2].bits);
        xxemul_dotnet_vm_collect_callbacks(vm, scope);
        added = record->collection->count;
        if (status == XXEMUL_STATUS_OK && first > c->count) status = list_bad_argument(vm, "Index must be within the bounds of the List.", "index");
        if (status == XXEMUL_STATUS_OK && added > UINT32_MAX - c->count) status = XXEMUL_STATUS_LIMIT_REACHED;
        if (status == XXEMUL_STATUS_OK && added) status = collection_reserve(h, c, c->count + added);
        if (status == XXEMUL_STATUS_OK && added) {
            memmove(c->items + first + added, c->items + first, (size_t)((int64_t)c->count - first) * sizeof(*c->items));
            memcpy(c->items + first, record->collection->items, added * sizeof(*c->items));
            c->count += added;
        }
        if (status == XXEMUL_STATUS_OK) ++c->version;
        host_unroot(h, &root);
        return status;
    }
    if (count >= 2 && count <= 4 && (!strcmp(name, "LastIndexOf") || (count > 2 && !strcmp(name, "IndexOf")))) {
        const int last = name[0] == 'L';
        if (count > 2 && !integer(a[2], &first)) return XXEMUL_STATUS_DECODE_ERROR;
        if (count == 4 && !integer(a[3], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
        if (!last) {
            if (first > c->count) return list_bad_argument(vm, list_index_text, "index");
            if (count == 3) amount = (int64_t)c->count - first;
            else if (amount < 0 || first > (int64_t)c->count - amount)
                return list_bad_argument(vm, "Count must be positive and count must refer to a location within the string/array/collection.", "count");
            if (first < 0) return list_bad_argument(vm, list_index_text, "startIndex");
        } else {
            if (count == 2) first = (int64_t)c->count - 1;
            if (count == 3) {
                if (first >= c->count) return list_bad_argument(vm, list_index_text, "index");
                amount = first + 1;
            }
            if (c->count && first < 0) return list_bad_argument(vm, "Non-negative number required.", "index");
            if (c->count && amount < 0) return list_bad_argument(vm, "Non-negative number required.", "count");
            if (!c->count) amount = 0;
            else if (first >= c->count || amount > first + 1)
                return list_bad_argument(vm, "Larger than collection size.", first >= c->count ? "index" : "count");
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, UINT32_MAX);
        for (i = 0; i < (uint32_t)amount; ++i) {
            const uint32_t at = (uint32_t)(last ? first - i : first + i);
            int equal;
            if (at >= c->count) break;
            status = collection_equal(vm, c->type->arguments, c->items[at], a[1], &equal);
            if (status != XXEMUL_STATUS_OK) return status;
            if (equal) {
                *out = value(XXEMUL_DOTNET_VALUE_I4, at);
                break;
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if ((count == 2 && (!strcmp(name, "FindLast") || !strcmp(name, "TrueForAll"))) ||
        (count >= 2 && count <= 4 && (!strcmp(name, "FindIndex") || !strcmp(name, "FindLastIndex"))))
        return list_find(h, vm, c, name, a, count, out);
    if (count == 2 && !strcmp(name, "RemoveAll")) return list_remove_all(vm, c, (uint32_t)a[1].bits, out);
    if (count == 2 && !strcmp(name, "ConvertAll")) {
        const xxemul_dotnet_type *type = &((const xxemul_dotnet_method *)m)->signature.return_type;
        bcl_object *record;
        bcl_root root = {0};
        uint32_t created;
        unsigned scope;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "converter");
        type = xxemul_dotnet_vm_closed_type(vm, type->name);
        if (!type) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = list_new(h, vm, type, c->count, &record);
        if (status != XXEMUL_STATUS_OK) return status;
        created = record->reference;
        root.reference = &created;
        host_root(h, vm, &root);
        scope = xxemul_dotnet_vm_collect_callbacks(vm, 1);
        for (i = 0; status == XXEMUL_STATUS_OK && i < c->count; ++i) {
            xxemul_dotnet_value item = c->items[i], converted;
            status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)a[1].bits, &item, 1, &converted);
            if (status == XXEMUL_STATUS_OK) status = collection_append(h, record->collection, converted);
        }
        xxemul_dotnet_vm_collect_callbacks(vm, scope);
        host_unroot(h, &root);
        if (status == XXEMUL_STATUS_OK) *out = object_value(created);
        return status;
    }
    *handled = 0;
    return XXEMUL_STATUS_OK;
}

static xxemul_status collection_more(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, const xxemul_dotnet_method_info *m,
                                     const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out, int *handled)
{
    const char *name = m->name;
    int64_t size;
    *handled = 1;
    if (c->kind == COLLECTION_LIST) {
        xxemul_status status = list_range_call(h, vm, c, name, m, a, count, out, handled);
        if (status != XXEMUL_STATUS_OK || *handled) return status;
        *handled = 1;
    }
    if (!strcmp(name, "CopyTo") && count >= 2 && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        (c->kind == COLLECTION_LIST || c->kind == COLLECTION_SET || c->kind == COLLECTION_SORTED_SET)) {
        /* List<T>.CopyTo(array), HashSet<T>.CopyTo(array[, index, count]) */
        if (count == 2) return collection_copy_to(h, vm, c, 0, 0, 0, a[1], value(XXEMUL_DOTNET_VALUE_I4, 0));
        if (count == 4 && c->kind != COLLECTION_LIST) {
            uint32_t whole = c->count;
            xxemul_status status;
            size_t room;
            int64_t at;
            if (!integer(a[3], &size) || !integer(a[2], &at)) return XXEMUL_STATUS_DECODE_ERROR;
            if (a[1].bits && at >= 0 && size < 0)
                return list_bad_argument(vm, c->kind == COLLECTION_SET ? "Non negative number is required." : "Index is less than zero.", "count");
            if (a[1].bits && at >= 0 && xxemul_dotnet_vm_array_length(vm, (uint32_t)a[1].bits, &room) == XXEMUL_STATUS_OK &&
                (at > (int64_t)room || size > (int64_t)room - at))
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                    "Destination array is not long enough to copy all the items in the collection. Check array index and length.", NULL);
            if (size < whole && size >= 0) c->count = (uint32_t)size;
            status = collection_copy_to(h, vm, c, 0, 0, 0, a[1], a[2]);
            c->count = whole;
            return status;
        }
    }
    if (c->kind == COLLECTION_LIST && count == 5 && !strcmp(name, "CopyTo")) {
        /* CopyTo(index, array, arrayIndex, count) */
        bcl_collection part = *c;
        int64_t first;
        if (!integer(a[1], &first) || !integer(a[4], &size)) return XXEMUL_STATUS_DECODE_ERROR;
        if ((int64_t)c->count - first < size) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", list_offset_text, NULL);
        if (!a[2].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "dest");
        if (size < 0) return list_bad_argument(vm, "Non-negative number required.", "length");
        if (first < 0) return list_bad_argument(vm, "Number was less than the array's lower bound in the first dimension.", "srcIndex");
        part.items = c->items ? c->items + first : NULL;
        part.count = (uint32_t)size;
        return collection_copy_to(h, vm, &part, 0, 0, 0, a[2], a[3]);
    }
    if (count == 2 && !strcmp(name, "RemoveWhere") && (c->kind == COLLECTION_SET || c->kind == COLLECTION_SORTED_SET) && !c->range_source)
        return set_remove_where(h, vm, c, (uint32_t)a[1].bits, out);
    if (count == 1 && !strcmp(name, "TrimExcess")) {
        /* Only List<T> and SortedList<,> show their capacity. */
        if (c->kind == COLLECTION_LIST) return c->count < (uint32_t)((double)c->capacity * 0.9) ? collection_resize(h, c, c->count) : XXEMUL_STATUS_OK;
        if (c->kind == COLLECTION_SET) {
            /* The set is packed: new items go to the end again. */
            uint32_t i, used = 0;
            for (i = 0; i < c->used; ++i) if (c->entries[i].occupied) c->entries[used++] = c->entries[i];
            c->used = used;
            c->free_slot = 0;
            ++c->version;
            for (i = 0; i < c->capacity; ++i) c->buckets[i] = 0;
            for (i = 0; i < used; ++i) {
                uint32_t *bucket = c->buckets + collection_bucket(c->entries[i].hash, c->capacity);
                c->entries[i].next = *bucket;
                *bucket = i + 1;
            }
            return XXEMUL_STATUS_OK;
        }
        if (c->kind == COLLECTION_SORTED_LIST && c->count < (uint32_t)((double)c->room * 0.9)) c->room = c->count;
        return XXEMUL_STATUS_OK;
    }
    if (c->kind == COLLECTION_SORTED_LIST && (!strcmp(name, "get_Capacity") || !strcmp(name, "set_Capacity"))) {
        if (count == 1) *out = value(XXEMUL_DOTNET_VALUE_I4, c->room);
        else {
            if (!integer(a[1], &size)) return XXEMUL_STATUS_DECODE_ERROR;
            if (size < c->count) return list_bad_argument(vm, "capacity was less than the current size.", "value");
            c->room = (uint32_t)size;
        }
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "OnDeserialization")) return XXEMUL_STATUS_OK;
    *handled = 0;
    return XXEMUL_STATUS_OK;
}
