/* SPDX-License-Identifier: MIT */

static xxemul_dotnet_type legacy_elements[] = {
    {.element_type = 28, .name = "System.Object", .supported = 1},
    {.element_type = 28, .name = "System.Object", .supported = 1}
};
static const xxemul_dotnet_type legacy_list = {
    .element_type = 18, .name = "System.Collections.ArrayList", .supported = 1, .argument_count = 1, .arguments = legacy_elements
};
static const xxemul_dotnet_type legacy_table = {
    .element_type = 18, .name = "System.Collections.Hashtable", .supported = 1, .argument_count = 2, .arguments = legacy_elements
};

static xxemul_status legacy_collection_storage(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                              uint32_t reference, const xxemul_dotnet_type *type, bcl_collection **out)
{
    bcl_object *record = attach(h, vm, reference, BCL_COLLECTION);
    if (!record) return XXEMUL_STATUS_LIMIT_REACHED;
    if (record->collection) return XXEMUL_STATUS_INVALID_IMAGE;
    record->collection = host_alloc(h, sizeof(*record->collection));
    if (!record->collection) return XXEMUL_STATUS_LIMIT_REACHED;
    *record->collection = (bcl_collection){.kind = type == &legacy_list ? COLLECTION_LIST : COLLECTION_DICTIONARY,
                                           .type = type, .owner = reference};
    *out = record->collection;
    return XXEMUL_STATUS_OK;
}

static xxemul_status legacy_collection_clone(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                            bcl_collection *c, xxemul_dotnet_value *out)
{
    bcl_collection *copy;
    xxemul_dotnet_root root;
    uint32_t reference, index;
    xxemul_status status = xxemul_dotnet_vm_new_object(vm, c->type->name, &reference);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(reference));
    status = legacy_collection_storage(h, vm, reference, c->type, &copy);
    if (status == XXEMUL_STATUS_OK) {
        copy->comparer = c->comparer;
        if (c->kind == COLLECTION_LIST) {
            for (index = 0; index < c->count && status == XXEMUL_STATUS_OK; ++index)
                status = collection_append(h, copy, c->items[index]);
        } else {
            for (index = 0; index < c->used && status == XXEMUL_STATUS_OK; ++index) {
                const bcl_collection_entry *entry = c->entries + index;
                if (entry->occupied) status = collection_insert(h, copy, entry->hash, entry->key, entry->value);
            }
        }
    }
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status legacy_collection_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                           const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                           size_t count, xxemul_dotnet_value *out, int *handled)
{
    const char *name = m->name, *sig = m->signature;
    const xxemul_dotnet_type *type;
    bcl_object *record;
    bcl_collection *c;
    xxemul_status status;
    *handled = 0;
    if (!m->has_this || !count || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_OK;
    if (!strcmp(m->type_name, legacy_list.name)) type = &legacy_list;
    else if (!strcmp(m->type_name, legacy_table.name)) type = &legacy_table;
    else {
        record = lookup(h, vm, (uint32_t)a[0].bits);
        if (!record || record->kind != BCL_COLLECTION || !record->collection) return XXEMUL_STATUS_OK;
        type = record->collection->type;
        if (type != &legacy_list && type != &legacy_table) return XXEMUL_STATUS_OK;
    }
    *handled = 1;
    if (!strcmp(name, ".ctor")) {
        int64_t capacity = 0;
        uint32_t comparer = 0;
        if (count == 2 && !strcmp(sig, "(System.Int32)System.Void")) {
            if (!integer(a[1], &capacity)) return XXEMUL_STATUS_DECODE_ERROR;
            if (capacity < 0 || capacity > INT32_MAX)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.", "capacity");
        } else if (count == 2 && type == &legacy_table && !strcmp(sig, "(System.Collections.IEqualityComparer)System.Void")) {
            comparer = (uint32_t)a[1].bits;
            if (comparer) {
                const bcl_object *comparison = lookup(h, vm, comparer);
                if (!comparison || comparison->kind != BCL_COMPARER || !comparison->codec)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
        } else if (!(count == 1 && !strcmp(sig, "()System.Void"))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = legacy_collection_storage(h, vm, (uint32_t)a[0].bits, type, &c);
        if (status == XXEMUL_STATUS_OK) {
            c->comparer = comparer;
            if (capacity) status = collection_reserve(h, c, (uint32_t)capacity);
        }
        return status;
    }
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if (!record || record->kind != BCL_COLLECTION || !(c = record->collection)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (count == 1 && !strcmp(name, "Clone")) return legacy_collection_clone(h, vm, c, out);
    if (type == &legacy_list) {
        if (count == 2 && !strcmp(name, "Add") && !strcmp(sig, "(System.Object)System.Int32")) {
            uint32_t index = c->count;
            status = collection_append(h, c, a[1]);
            if (status == XXEMUL_STATUS_OK) *out = value(XXEMUL_DOTNET_VALUE_I4, index);
            return status;
        }
        if (count == 2 && !strcmp(name, "Sort") && !strcmp(sig, "(System.Collections.IComparer)System.Void"))
            return collection_sort(h, vm, c, 0, (uint32_t)a[1].bits, c->capacity, 0, NULL);
        if (count == 2 && !strcmp(name, "ToArray") && !strcmp(sig, "(System.Type)System.Array")) {
            bcl_object *element = lookup(h, vm, (uint32_t)a[1].bits);
            everyday_array array;
            xxemul_dotnet_root root;
            uint32_t reference, i;
            if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "type");
            if (!element || element->kind != BCL_TYPE || !element->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_dotnet_vm_new_array(vm, element->name, c->count, &reference);
            if (status != XXEMUL_STATUS_OK) return status;
            xxemul_dotnet_vm_push_root(vm, &root, object_value(reference));
            status = everyday_read_array(vm, object_value(reference), &array, "System.NullReferenceException");
            for (i = 0; status == XXEMUL_STATUS_OK && i < c->count; ++i)
                status = everyday_array_set_object(vm, &array, i, c->items[i], "System.InvalidCastException");
            if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
            xxemul_dotnet_vm_pop_root(vm, &root);
            return status;
        }
    } else if (count >= 2 && (!strcmp(name, "Add") || !strcmp(name, "get_Item"))) {
        uint32_t hash, *link = NULL;
        status = collection_find(h, vm, c, a[1], &hash, &link);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!strcmp(name, "get_Item")) {
            *out = link && *link ? c->entries[*link - 1].value : object_value(0);
            return XXEMUL_STATUS_OK;
        }
        if (count != 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (link && *link) {
            char *existing, *incoming, *message;
            size_t existing_size, incoming_size, bytes;
            status = stringify(h, vm, c->entries[*link - 1].key, &existing, &existing_size);
            if (status != XXEMUL_STATUS_OK) return status;
            status = stringify(h, vm, a[1], &incoming, &incoming_size);
            if (status == XXEMUL_STATUS_OK) {
                bytes = existing_size + incoming_size + 96;
                message = host_alloc(h, bytes);
                if (!message) status = XXEMUL_STATUS_LIMIT_REACHED;
                else {
                    snprintf(message, bytes, "Item has already been added. Key in dictionary: '%s'  Key being added: '%s'", existing, incoming);
                    status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, NULL);
                    host_free(h, message, bytes);
                }
                host_free(h, incoming, incoming_size + 1);
            }
            host_free(h, existing, existing_size + 1);
            return status;
        }
        return collection_insert(h, c, hash, a[1], a[2]);
    } else if (count == 2 && !strcmp(name, "Contains")) {
        return collection_map_call(h, vm, c, "ContainsKey", a, count, out);
    } else if (!strcmp(name, "GetEnumerator")) {
        /* IDictionaryEnumerator needs DictionaryEntry value storage. */
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return collection_call(h, vm, record, m, a, count, out);
}
