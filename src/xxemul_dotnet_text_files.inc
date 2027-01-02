/* SPDX-License-Identifier: MIT */

/* Text files belong to this BCL host. Registered assembly images and their
 * existing logical paths are handled by the assembly services. */
struct bcl_virtual_file {
    bcl_virtual_file *next;
    char *path, *text;
    size_t length;
    int directory;
};

static void vfs_release(xxemul_dotnet_bcl_host *h, bcl_virtual_file *entry)
{
    host_free(h, entry->path, strlen(entry->path) + 1);
    host_free(h, entry->text, entry->length + 1);
    host_free(h, entry, sizeof(*entry));
}

static void vfs_clear(xxemul_dotnet_bcl_host *h)
{
    while (h->files) {
        bcl_virtual_file *entry = h->files;
        h->files = entry->next;
        vfs_release(h, entry);
    }
}

static int vfs_separator(char ch)
{
    return ch == '/' || ch == '\\';
}

static char *vfs_key(char *out, const char *path, size_t length)
{
    size_t start = 0, end = 0, used = 0;
    if (!length || vfs_separator(path[0])) return NULL;
    for (end = 0; end <= length; ++end) {
        size_t size;
        if (end < length && !vfs_separator(path[end])) {
            unsigned ch = (uint8_t)path[end];
            if (ch < 32 || ch >= 127 || strchr(":*?\"<>|", (int)ch)) return NULL;
            continue;
        }
        size = end - start;
        if (size == 2 && !memcmp(path + start, "..", 2)) {
            if (!used) return NULL;
            while (used && out[used - 1] != '/') --used;
            if (used) --used;
        } else if (size && (size != 1 || path[start] != '.')) {
            if (used) out[used++] = '/';
            memcpy(out + used, path + start, size);
            used += size;
        }
        start = end + 1;
    }
    out[used] = 0;
    return out;
}

static int vfs_prefix(const char *text, const char *key, size_t length)
{
    size_t i;
    for (i = 0; i < length; ++i)
        if (!text[i] || everyday_upper((uint8_t)text[i]) != everyday_upper((uint8_t)key[i])) return 0;
    return 1;
}

static bcl_virtual_file **vfs_find(xxemul_dotnet_bcl_host *h, const char *key, size_t length)
{
    bcl_virtual_file **link = &h->files;
    while (*link && !(vfs_prefix((*link)->path, key, length) && !(*link)->path[length])) link = &(*link)->next;
    return link;
}

static int vfs_folder_missing(xxemul_dotnet_bcl_host *h, const char *key)
{
    const char *slash = strrchr(key, '/');
    const bcl_virtual_file *parent = slash ? *vfs_find(h, key, (size_t)(slash - key)) : NULL;
    return slash && (!parent || !parent->directory);
}

static xxemul_status vfs_missing(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *key)
{
    return xxemul_dotnet_vm_raise_type(vm, vfs_folder_missing(h, key) ? "System.IO.DirectoryNotFoundException" :
                                                                        "System.IO.FileNotFoundException");
}

static xxemul_status vfs_create(xxemul_dotnet_bcl_host *h, const char *key, size_t length, int directory,
                                bcl_virtual_file **out)
{
    bcl_virtual_file *entry = host_alloc(h, sizeof(*entry));
    if (!entry) return XXEMUL_STATUS_LIMIT_REACHED;
    *entry = (bcl_virtual_file){0};
    entry->path = host_string(h, key, length);
    if (!entry->path) {
        host_free(h, entry, sizeof(*entry));
        return XXEMUL_STATUS_LIMIT_REACHED;
    }
    entry->directory = directory;
    entry->next = h->files;
    h->files = entry;
    *out = entry;
    return XXEMUL_STATUS_OK;
}

static xxemul_status vfs_save(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *key,
                              const char *text, size_t length, int append)
{
    const char *slash = strrchr(key, '/');
    bcl_virtual_file *entry = *vfs_find(h, key, strlen(key));
    size_t previous = entry && append ? entry->length : 0;
    char *copy;
    xxemul_status status;
    if (slash) {
        const bcl_virtual_file *parent = *vfs_find(h, key, (size_t)(slash - key));
        if (!parent || !parent->directory) return xxemul_dotnet_vm_raise_type(vm, "System.IO.DirectoryNotFoundException");
    }
    if (entry && entry->directory) return xxemul_dotnet_vm_raise_type(vm, "System.UnauthorizedAccessException");
    if (previous > h->config.max_image_bytes || length > h->config.max_image_bytes - previous) return XXEMUL_STATUS_LIMIT_REACHED;
    copy = host_alloc(h, previous + length + 1);
    if (!copy) return XXEMUL_STATUS_LIMIT_REACHED;
    if (previous) memcpy(copy, entry->text, previous);
    if (length) memcpy(copy + previous, text, length);
    copy[previous + length] = 0;
    if (!entry) {
        status = vfs_create(h, key, strlen(key), 0, &entry);
        if (status != XXEMUL_STATUS_OK) {
            host_free(h, copy, previous + length + 1);
            return status;
        }
    }
    host_free(h, entry->text, entry->length + 1);
    entry->text = copy;
    entry->length = previous + length;
    return XXEMUL_STATUS_OK;
}

static xxemul_status vfs_read_lines(xxemul_dotnet_vm *vm, const bcl_virtual_file *entry, xxemul_dotnet_value *out)
{
    size_t at, start, count = 0, line = 0;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    for (at = 0; at < entry->length; ++count) {
        while (at < entry->length && entry->text[at] != '\r' && entry->text[at] != '\n') ++at;
        if (at < entry->length && entry->text[at++] == '\r' && at < entry->length && entry->text[at] == '\n') ++at;
    }
    status = xxemul_dotnet_vm_new_array(vm, "System.String", count, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (at = 0; at < entry->length; ++line) {
        xxemul_dotnet_value text;
        start = at;
        while (at < entry->length && entry->text[at] != '\r' && entry->text[at] != '\n') ++at;
        status = text_result(vm, entry->text + start, at - start, &text);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, line, text);
        if (status != XXEMUL_STATUS_OK) break;
        if (at < entry->length && entry->text[at++] == '\r' && at < entry->length && entry->text[at] == '\n') ++at;
    }
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status vfs_list(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *key, xxemul_dotnet_value *out)
{
    bcl_virtual_file *entry;
    size_t length = strlen(key), count = 0, i = 0;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    for (entry = h->files; entry; entry = entry->next)
        if (!entry->directory && vfs_prefix(entry->path, key, length) && (!length || entry->path[length] == '/') &&
            !strchr(entry->path + length + (length != 0), '/')) ++count;
    status = xxemul_dotnet_vm_new_array(vm, "System.String", count, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (entry = h->files; entry; entry = entry->next) {
        if (!entry->directory && vfs_prefix(entry->path, key, length) && (!length || entry->path[length] == '/') &&
            !strchr(entry->path + length + (length != 0), '/')) {
            size_t j, path_length = strlen(entry->path);
            char *path = host_string(h, entry->path, path_length);
            xxemul_dotnet_value text;
            if (!path) {
                status = XXEMUL_STATUS_LIMIT_REACHED;
                break;
            }
            for (j = 0; j < path_length; ++j) if (path[j] == '/') path[j] = '\\';
            status = text_result(vm, path, path_length, &text);
            host_free(h, path, path_length + 1);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i++, text);
            if (status != XXEMUL_STATUS_OK) break;
        }
    }
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status vfs_path_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                   const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    size_t length, next_length, end, leaf, dot, total, prefix;
    const char *name = m->name, *path, *next;
    char *combined;
    xxemul_status status;
    if (count != 1 && count != 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    path = get_string(vm, a[0], &length);
    if (!path) {
        if (!strcmp(name, "Combine")) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "path1");
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    leaf = length;
    while (leaf && !vfs_separator(path[leaf - 1]) && path[leaf - 1] != ':') --leaf;
    dot = length;
    while (dot > leaf && path[dot - 1] != '.') --dot;
    dot = dot > leaf ? dot - 1 : length;
    if (count == 1) {
        if (!strcmp(name, "GetFileNameWithoutExtension")) return text_result(vm, path + leaf, dot - leaf, out);
        if (!strcmp(name, "GetDirectoryName")) {
            end = leaf;
            while (end && vfs_separator(path[end - 1])) --end;
            return text_result(vm, path, end, out);
        }
        if (!strcmp(name, "GetExtension")) return text_result(vm, path + dot, dot + 1 < length ? length - dot : 0, out);
        if (!strcmp(name, "HasExtension")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, dot + 1 < length);
            return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    next = get_string(vm, a[1], &next_length);
    if (!strcmp(name, "ChangeExtension")) {
        if (!next || !length) return text_result(vm, path, dot, out);
        end = dot;
        prefix = !next_length || next[0] != '.';
    } else if (!strcmp(name, "Combine")) {
        if (!next) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "path2");
        if (!next_length) { *out = a[0]; return XXEMUL_STATUS_OK; }
        if (!length || vfs_separator(next[0]) || (next_length >= 2 && next[1] == ':')) { *out = a[1]; return XXEMUL_STATUS_OK; }
        end = length;
        prefix = !vfs_separator(path[length - 1]) && path[length - 1] != ':';
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (next_length > SIZE_MAX - end - prefix - 1) return XXEMUL_STATUS_LIMIT_REACHED;
    total = end + prefix + next_length;
    combined = host_alloc(h, total + 1);
    if (!combined) return XXEMUL_STATUS_LIMIT_REACHED;
    memcpy(combined, path, end);
    if (prefix) combined[end] = name[0] == 'C' && name[1] == 'h' ? '.' : '\\';
    memcpy(combined + end + prefix, next, next_length);
    status = text_result(vm, combined, total, out);
    host_free(h, combined, total + 1);
    return status;
}

static xxemul_status vfs_read_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                   const bcl_virtual_file *entry, xxemul_dotnet_value *out)
{
    const uint8_t *bytes = (const uint8_t *)entry->text;
    size_t n = entry->length;
    if (n >= 2 && ((bytes[0] == 255 && bytes[1] == 254) || (bytes[0] == 254 && bytes[1] == 255))) {
        size_t length = (n - 2) / 2, i;
        uint16_t *units;
        xxemul_status status;
        if (!length) return text_result(vm, "", 0, out);
        units = host_alloc(h, length * sizeof(*units));
        if (!units) return XXEMUL_STATUS_LIMIT_REACHED;
        for (i = 0; i < length; ++i) units[i] = (uint16_t)encoding_utf16_unit(bytes + 2 + i * 2, bytes[0] == 254);
        status = units_to_text(h, vm, units, length, out);
        host_free(h, units, length * sizeof(*units));
        return status;
    }
    if (n >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3)) {
        bytes += 3;
        n -= 3;
    }
    return text_result(vm, (const char *)bytes, n, out);
}

/* Store the actual bytes so FileInfo.Length, ReadAllBytes and subsequent
 * append operations all observe the same file. Write the preamble once. */
static xxemul_status vfs_flush(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *writer)
{
    const uint16_t *units = (const uint16_t *)writer->bytes;
    size_t used = 0, i, capacity;
    int big = writer->codec == ENCODING_UTF16_BE;
    uint8_t *bytes;
    xxemul_status status;
    if (!writer->length && !writer->insensitive) return XXEMUL_STATUS_OK;
    if (writer->length > (SIZE_MAX - 3) / 3) return XXEMUL_STATUS_LIMIT_REACHED;
    capacity = writer->length * 3 + 3;
    bytes = host_alloc(h, capacity);
    if (!bytes) return XXEMUL_STATUS_LIMIT_REACHED;
    if (writer->insensitive) {
        if (writer->codec == ENCODING_UTF8) {
            memcpy(bytes, "\xef\xbb\xbf", 3);
            used = 3;
        } else if (writer->codec != ENCODING_ASCII) {
            bytes[big] = 0xff;
            bytes[!big] = 0xfe;
            used = 2;
        }
    }
    for (i = 0; i < writer->length; ++i) {
        uint32_t ch = units[i];
        if (writer->codec == ENCODING_UTF8) {
            if (ch >= 0xd800 && ch <= 0xdbff && i + 1 < writer->length && units[i+1] >= 0xdc00 && units[i+1] <= 0xdfff)
                ch = 0x10000 + ((ch - 0xd800) << 10) + units[++i] - 0xdc00;
            else if (ch >= 0xd800 && ch <= 0xdfff) ch = 0xfffd;
            used += utf8_write((char *)bytes + used, ch);
        } else if (writer->codec == ENCODING_ASCII) bytes[used++] = ch > 127 ? '?' : (uint8_t)ch;
        else {
            bytes[used + big] = (uint8_t)ch;
            bytes[used + !big] = (uint8_t)(ch >> 8);
            used += 2;
        }
    }
    status = vfs_save(h, vm, writer->name, (const char *)bytes, used, 1);
    host_free(h, bytes, capacity);
    if (status == XXEMUL_STATUS_OK) {
        writer->length = 0;
        writer->insensitive = 0;
    }
    return status;
}

static xxemul_status vfs_writer_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *writer,
                                     const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                     size_t count, xxemul_dotnet_value *out)
{
    int close = !strcmp(m->name, "Close") || !strcmp(m->name, "Dispose");
    if (count == 1 && (close || !strcmp(m->name, "Flush"))) {
        xxemul_status status;
        if (writer->closed) return XXEMUL_STATUS_OK;
        status = vfs_flush(h, vm, writer);
        if (status == XXEMUL_STATUS_OK && close) writer->closed = 1;
        return status;
    }
    if (!strcmp(m->name, "ToString")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return string_writer_call(h, vm, writer, m, a, count, out);
}

static xxemul_status bcl_text_file_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                      size_t count, xxemul_dotnet_value *out)
{
    const char *type = m->type_name, *name = m->name, *path;
    int file = !strcmp(type, "System.IO.File"), directory = !strcmp(type, "System.IO.Directory");
    int reader = !strcmp(type, "System.IO.StreamReader"), writer = !strcmp(type, "System.IO.StreamWriter");
    int info = !strcmp(type, "System.IO.FileInfo");
    char *key;
    size_t length;
    bcl_virtual_file *entry, **link;
    bcl_object *record;
    xxemul_status status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(type, "System.IO.Path")) return vfs_path_call(h, vm, m, a, count, out);
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (m->has_this && strcmp(name, ".ctor")) {
        record = lookup(h, vm, (uint32_t)a[0].bits);
        if (record && record->kind == BCL_FILE_INFO && count == 1 && !strcmp(name, "get_Length")) {
            if (record->module) xxemul_dotnet_data(record->module->program, &length);
            else {
                entry = *vfs_find(h, record->name, strlen(record->name));
                if (!entry || entry->directory) return xxemul_dotnet_vm_raise_type(vm, "System.IO.FileNotFoundException");
                length = entry->length;
            }
            *out = value(XXEMUL_DOTNET_VALUE_I8, length);
            return XXEMUL_STATUS_OK;
        }
        if (record && record->kind == BCL_UTILITY && record->channel == BCL_FILE_WRITER)
            return vfs_writer_call(h, vm, record, m, a, count, out);
        if (reader && record && record->kind == BCL_UTILITY && record->channel == BCL_STRING_READER)
            return string_reader_call(h, vm, record, m, a, count, out);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (!file && !directory && !reader && !writer && !info) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((reader || writer || info) && !(count == 2 && !strcmp(m->signature, "(System.String)System.Void")) &&
        !(writer && ((count == 3 && !strcmp(m->signature, "(System.String,System.Boolean)System.Void")) ||
                     (count == 4 && !strcmp(m->signature, "(System.String,System.Boolean,System.Text.Encoding)System.Void")))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    path = get_string(vm, a[m->has_this ? 1 : 0], &length);
    if (!path) {
        if (!strcmp(name, "Exists")) { *out = value(XXEMUL_DOTNET_VALUE_I4, 0); return XXEMUL_STATUS_OK; }
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "path");
    }
    if (info) {
        bcl_module *member;
        for (member = h->modules; member; member = member->next)
            if (length && strlen(member->location) == length && !memcmp(member->location, path, length)) {
                record = attach(h, vm, (uint32_t)a[0].bits, BCL_FILE_INFO);
                if (!record) return XXEMUL_STATUS_LIMIT_REACHED;
                record->module = member;
                return XXEMUL_STATUS_OK;
            }
    }
    key = host_alloc(h, length + 1);
    if (!key) return XXEMUL_STATUS_LIMIT_REACHED;
    if (!vfs_key(key, path, length)) goto done;
    if (!*key && !directory) goto done;
    link = vfs_find(h, key, strlen(key));
    entry = *link;
    if (info) {
        record = attach(h, vm, (uint32_t)a[0].bits, BCL_FILE_INFO);
        if (!record) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        record->name = host_string(h, key, strlen(key));
        status = record->name ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    } else if (file && count == 1 && !strcmp(name, "ReadAllBytes")) {
        if (!entry || entry->directory) status = vfs_missing(h, vm, key);
        else status = bytes_result(vm, (const uint8_t *)entry->text, entry->length, out);
    } else if (file && count == 2 && !strcmp(name, "WriteAllBytes")) {
        uint8_t *bytes;
        size_t bytes_length;
        status = byte_array(h, vm, a[1], &bytes, &bytes_length);
        if (status == XXEMUL_STATUS_OK) {
            status = vfs_save(h, vm, key, (const char *)bytes, bytes_length, 0);
            host_free(h, bytes, bytes_length ? bytes_length : 1);
        }
    } else if (!strcmp(name, "Exists") && count == 1) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, (entry && entry->directory == directory) || (directory && !*key));
        status = XXEMUL_STATUS_OK;
    } else if (directory && !strcmp(name, "CreateDirectory") && count == 1) {
        size_t i;
        uint32_t reference;
        status = XXEMUL_STATUS_OK;
        for (i = 0; key[i]; ++i) {
            if (key[i] == '/') {
                entry = *vfs_find(h, key, i);
                if (!entry) status = vfs_create(h, key, i, 1, &entry);
                if (status != XXEMUL_STATUS_OK || !entry->directory) break;
            }
        }
        if (status == XXEMUL_STATUS_OK && key[i]) status = xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
        if (status == XXEMUL_STATUS_OK && *key) {
            entry = *vfs_find(h, key, i);
            if (!entry) status = vfs_create(h, key, i, 1, &entry);
            else if (!entry->directory) status = xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
        }
        if (status == XXEMUL_STATUS_OK) {
            status = xxemul_dotnet_vm_new_object(vm, "System.IO.DirectoryInfo", &reference);
            if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        }
    } else if (directory && !strcmp(name, "GetFiles") && count == 1) {
        status = (entry && entry->directory) || !*key ? vfs_list(h, vm, key, out) :
            xxemul_dotnet_vm_raise_type(vm, "System.IO.DirectoryNotFoundException");
    } else if ((file || directory) && !strcmp(name, "Delete") && count == 1) {
        if (!entry || entry->directory != directory) {
            status = directory ? xxemul_dotnet_vm_raise_type(vm, "System.IO.DirectoryNotFoundException") :
                entry ? xxemul_dotnet_vm_raise_type(vm, "System.UnauthorizedAccessException") :
                /* Deleting a file that does not exist is an error only if its folder does not exist either. */
                vfs_folder_missing(h, key) ? vfs_missing(h, vm, key) : XXEMUL_STATUS_OK;
        } else {
            const bcl_virtual_file *child;
            size_t prefix = strlen(key);
            for (child = directory ? h->files : NULL; child; child = child->next)
                if (vfs_prefix(child->path, key, prefix) && child->path[prefix] == '/') break;
            if (child) status = xxemul_dotnet_vm_raise_detail(vm, "System.IO.IOException", "The directory is not empty.", NULL);
            else {
                *link = entry->next;
                vfs_release(h, entry);
                status = XXEMUL_STATUS_OK;
            }
        }
    } else if (file && (!strcmp(name, "ReadAllText") || !strcmp(name, "ReadAllLines")) && count == 1) {
        if (!entry || entry->directory) status = vfs_missing(h, vm, key);
        else if (name[7] == 'T') status = vfs_read_text(h, vm, entry, out);
        else {
            xxemul_dotnet_value text;
            status = vfs_read_text(h, vm, entry, &text);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_dotnet_root root;
                bcl_virtual_file decoded = {0};
                xxemul_dotnet_vm_push_root(vm, &root, text);
                decoded.text = (char *)get_string(vm, text, &decoded.length);
                status = decoded.text ? vfs_read_lines(vm, &decoded, out) : XXEMUL_STATUS_DECODE_ERROR;
                xxemul_dotnet_vm_pop_root(vm, &root);
            }
        }
    } else if (file && (!strcmp(name, "WriteAllText") || !strcmp(name, "AppendAllText")) && count == 2 &&
               !strcmp(m->signature, "(System.String,System.String)System.Void")) {
        size_t size = 0;
        const char *text = get_string(vm, a[1], &size);
        status = vfs_save(h, vm, key, text, size, name[0] == 'A');
    } else if (file && !strcmp(name, "Copy") && (count == 2 || count == 3)) {
        size_t target_length;
        const char *target = get_string(vm, a[1], &target_length);
        char *destination;
        if (!target) { status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException"); goto done; }
        if (!entry || entry->directory) { status = vfs_missing(h, vm, key); goto done; }
        destination = host_alloc(h, target_length + 1);
        if (!destination) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        if (vfs_key(destination, target, target_length)) {
            if ((count == 2 || !a[2].bits) && *vfs_find(h, destination, strlen(destination)))
                status = xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
            else status = vfs_save(h, vm, destination, entry->text, entry->length, 0);
        }
        host_free(h, destination, target_length + 1);
    } else if (reader) {
        if (!entry || entry->directory) status = vfs_missing(h, vm, key);
        else {
            xxemul_dotnet_value arguments[2] = {a[0]};
            record = attach(h, vm, (uint32_t)a[0].bits, BCL_UTILITY);
            if (!record) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
            record->channel = BCL_STRING_READER;
            status = vfs_read_text(h, vm, entry, arguments + 1);
            if (status == XXEMUL_STATUS_OK) status = string_reader_call(h, vm, record, m, arguments, 2, out);
        }
    } else if (writer) {
        int append = count >= 3 && a[2].bits;
        bcl_object *encoding = count == 4 ? lookup(h, vm, (uint32_t)a[3].bits) : NULL;
        if (count == 4 && (!encoding || encoding->kind != BCL_ENCODING)) {
            if (!a[3].bits) status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
            goto done;
        }
        record = attach(h, vm, (uint32_t)a[0].bits, BCL_UTILITY);
        if (!record) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        record->channel = BCL_FILE_WRITER;
        record->name = host_string(h, key, strlen(key));
        if (!record->name) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        status = builder_create(h, vm, record, a, 1);
        record->codec = encoding ? encoding->codec : ENCODING_UTF8;
        record->insensitive = encoding && (encoding->index == 1 || encoding->channel) && !(append && entry && entry->length);
        if (status == XXEMUL_STATUS_OK) status = vfs_save(h, vm, key, NULL, 0, append);
    }
done:
    host_free(h, key, length + 1);
    return status;
}
