/* SPDX-License-Identifier: MIT */

enum { WIN_RT_VERSION = 16, WIN_VERSION_FIXED_SIZE = 52, WIN_VERSION_BUFFER_TRAILER = 8 };
#define WIN_VERSION_BUFFER_MARKER UINT32_C(0x56564552)

typedef struct win_version_node {
    size_t end, key, key_length, value, children;
    uint16_t length, text;
} win_version_node;

static size_t win_version_align(size_t offset)
{
    return (offset + 3u) & ~(size_t)3u;
}

static int win_version_read_node(const uint8_t *bytes, size_t offset, size_t limit, win_version_node *node)
{
    if (offset > limit || limit - offset < 6u) return 0;
    uint16_t span = win_le16(bytes + offset);
    if (span < 8u || span > limit - offset) return 0;
    node->end = offset + span;
    node->length = win_le16(bytes + offset + 2u);
    node->text = win_le16(bytes + offset + 4u);
    if (node->text > 1u) return 0;
    node->key = offset + 6u;
    size_t end = node->key;
    while (node->end - end >= 2u && win_le16(bytes + end)) end += 2u;
    if (node->end - end < 2u) return 0;
    node->key_length = (end - node->key) / 2u;
    node->value = win_version_align(end + 2u);
    if (!node->length && node->value > node->end) node->value = end;
    size_t value_bytes = (size_t)node->length * (node->text ? 2u : 1u);
    if (node->value > node->end || value_bytes > node->end - node->value) return 0;
    node->children = win_version_align(node->value + value_bytes);
    return 1;
}

static int win_version_root(const uint8_t *bytes, size_t size, win_version_node *root)
{
    const char key[] = "VS_VERSION_INFO";
    if (!win_version_read_node(bytes, 0u, size, root) || root->key_length != sizeof(key) - 1u || root->text) return 0;
    for (size_t i = 0u; i < root->key_length; ++i)
        if (win_le16(bytes + root->key + 2u * i) != (uint8_t)key[i]) return 0;
    return !root->length || (root->length == WIN_VERSION_FIXED_SIZE && win_le32(bytes + root->value) == UINT32_C(0xfeef04bd));
}

static uint8_t *win_version_resource(xxemul_windows *process, const char *path, size_t *size)
{
    char host[WIN_HOST_PATH_CAPACITY];
    process->last_error = 3u; /* ERROR_PATH_NOT_FOUND */
    if (!win_guest_path(process, path, host, sizeof(host))) return NULL;
    xx_io_device *file = xxemul_host_file_open(host, "rb");
    if (!file) { process->last_error = 2u; return NULL; }
    xx_pe pe;
    xx_pe_init(&pe, file, 0);
    uint8_t *bytes = NULL;
    int64_t offset = -1, length = 0;
    int best_rank = 4;
    uint32_t error = 193u; /* ERROR_BAD_EXE_FORMAT */
    xx_resource_state *cursor = xx_pe_create_resources_reading(&pe.format, NULL);
    if (cursor) {
        error = 1813u; /* ERROR_RESOURCE_TYPE_NOT_FOUND */
        do {
            const xx_resource_record *resource = xx_pe_get_current_resource(&pe.format, cursor);
            if (!resource || resource->type_id != WIN_RT_VERSION) continue;
            error = 1814u; /* ERROR_RESOURCE_NAME_NOT_FOUND */
            if (resource->name_id != 1u || resource->offset < 0 || resource->size < 8 || resource->size > UINT16_MAX) continue;
            uint32_t language = resource->language_id;
            int rank = language == 0u ? 0 : language == 0x409u ? 1 : language == 9u ? 2 : 3;
            if (rank >= best_rank) continue;
            best_rank = rank;
            offset = resource->offset;
            length = resource->size;
            if (!rank) break;
        } while (xx_pe_resource_move_to_next(&pe.format, cursor, NULL));
        if (cursor->failed) { offset = -1; error = 193u; }
        xx_pe_free_resources_reading(&pe.format, cursor);
    }
    if (offset >= 0) {
        bytes = malloc((size_t)length);
        win_version_node root;
        error = !bytes ? 8u : 13u; /* ERROR_NOT_ENOUGH_MEMORY or ERROR_INVALID_DATA */
        if (bytes && xx_io_read_at(file, offset, bytes, (size_t)length) && win_version_root(bytes, (size_t)length, &root)) {
            *size = root.end;
            error = 0u;
        }
    }
    xx_pe_destroy(&pe);
    xx_io_close(file);
    process->last_error = error;
    if (error) { free(bytes); return NULL; }
    return bytes;
}

static xxemul_status win_file_version_info(xxemul_windows *process, const uint64_t *args, int size_only, int wide, uint64_t *result)
{
    char path[1024];
    *result = 0u;
    if (!args[0] || (!size_only && (!args[2] || !args[3]))) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    win_path_read read = win_guest_file_text(process, args[0], path, sizeof(path), wide);
    if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
    if (size_only && args[1] && !win_store(process, args[1], 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    size_t size;
    uint8_t *bytes = win_version_resource(process, path, &size);
    if (!bytes) return XXEMUL_STATUS_OK;

    /* A second area holds ANSI query results without altering their original UTF-16 values. */
    size_t trailer = win_version_align(size);
    size_t capacity = trailer + WIN_VERSION_BUFFER_TRAILER + size;
    if (size_only) {
        *result = capacity;
        free(bytes);
        return XXEMUL_STATUS_OK;
    }
    size_t available = (uint32_t)args[2];
    if (available > capacity) available = capacity;
    int ok = win_write(process, args[3], bytes, size < available ? size : available);
    if (ok && available >= trailer + WIN_VERSION_BUFFER_TRAILER) {
        uint8_t metadata[WIN_VERSION_BUFFER_TRAILER];
        win_put32(metadata, WIN_VERSION_BUFFER_MARKER);
        win_put32(metadata + 4u, (uint32_t)available);
        ok = args[3] <= UINT64_MAX - trailer && win_write(process, args[3] + trailer, metadata, sizeof(metadata));
    }
    free(bytes);
    *result = ok;
    return ok ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_version_find_child(const uint8_t *bytes, win_version_node *parent, const uint16_t *key, size_t count)
{
    for (size_t offset = parent->children; offset < parent->end;) {
        win_version_node candidate;
        if (!win_version_read_node(bytes, offset, parent->end, &candidate)) return 0;
        if (candidate.key_length == count) {
            size_t i = 0u;
            while (i < count && win_resource_upper(win_le16(bytes + candidate.key + i * 2u)) == win_resource_upper(key[i])) ++i;
            if (i == count) { *parent = candidate; return 1; }
        }
        offset = win_version_align(candidate.end);
    }
    return 0;
}

static xxemul_status win_file_version_query(xxemul_windows *process, const uint64_t *args, int wide, uint8_t word_size, uint64_t *result)
{
    *result = 0u;
    if (!args[0] || !args[2]) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    uint16_t key[256];
    size_t count = 0u;
    if (args[1]) {
        unsigned width = wide ? 2u : 1u;
        for (; count < sizeof(key) / sizeof(key[0]); ++count) {
            uint64_t ch;
            if (args[1] > UINT64_MAX - count * width || !win_load(process, args[1] + count * width, (uint8_t)width, &ch))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!ch) break;
            key[count] = win_format_character((uint16_t)ch, wide, 1);
        }
        if (count == sizeof(key) / sizeof(key[0])) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    }

    uint64_t size;
    if (!win_load(process, args[0], 2u, &size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (size < 8u) { process->last_error = 13u; return XXEMUL_STATUS_OK; }
    uint8_t *bytes = malloc((size_t)size);
    if (!bytes) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
    xxemul_status status = XXEMUL_STATUS_OK;
    uint32_t error = 13u;
    win_version_node node;
    if (!win_read(process, args[0], bytes, (size_t)size)) { status = XXEMUL_STATUS_ADDRESS_FAULT; goto done; }
    if (!win_version_root(bytes, (size_t)size, &node)) goto done;
    for (size_t i = 0u; i < count;) {
        if (key[i] == '\\') { ++i; continue; }
        size_t start = i;
        while (i < count && key[i] != '\\') ++i;
        if (!win_version_find_child(bytes, &node, key + start, i - start)) {
            error = 1813u;
            if (args[3] && !win_store(process, args[3], 4u, 0u)) status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto done;
        }
    }

    size_t value = node.value;
    if (!wide && node.text && node.length) {
        size_t trailer = win_version_align((size_t)size);
        uint8_t metadata[WIN_VERSION_BUFFER_TRAILER];
        value = trailer + WIN_VERSION_BUFFER_TRAILER + node.value / 2u;
        if (args[0] > UINT64_MAX - value || xxemul_read_memory(process->emulator, args[0] + trailer, metadata, sizeof(metadata)) != XXEMUL_STATUS_OK ||
            win_le32(metadata) != WIN_VERSION_BUFFER_MARKER || win_le32(metadata + 4u) < value + node.length) goto done;
        for (size_t i = 0; i < node.length; ++i)
            bytes[node.value + i] = (uint8_t)win_format_character(win_le16(bytes + node.value + i * 2u), 1, 0);
        if (!win_write(process, args[0] + value, bytes + node.value, node.length)) { status = XXEMUL_STATUS_ADDRESS_FAULT; goto done; }
    }
    if (args[0] > UINT64_MAX - value || !win_store(process, args[2], word_size, args[0] + value) ||
        (args[3] && !win_store(process, args[3], 4u, node.length))) { status = XXEMUL_STATUS_ADDRESS_FAULT; goto done; }
    error = 0u;
    *result = 1u;
done:
    free(bytes);
    if (error && status == XXEMUL_STATUS_OK) process->last_error = error;
    return status;
}
