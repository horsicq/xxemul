/* SPDX-License-Identifier: MIT */

#if defined(_WIN32)
#include <bcrypt.h>
#endif

#define WIN_RPC_STRING_OWNER (UINT64_MAX - 3u)
#define WIN_OLE_TASK_MEM_OWNER (UINT64_MAX - 5u)

enum { WIN_RPC_UUID_TEXT_LENGTH = 37, WIN_OLE_GUID_TEXT_LENGTH = 39 };
static const uint8_t win_uuid_order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};

static uint64_t win_uuid_splitmix64(uint64_t *state)
{
    uint64_t value;
    *state += UINT64_C(0x9e3779b97f4a7c15);
    value = *state;
    value = (value ^ (value >> 30u)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27u)) * UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31u);
}

static int win_uuid_generate(xxemul_windows *process, uint8_t uuid[16])
{
    if (process->analysis_profile.deterministic) {
        uint64_t first = win_uuid_splitmix64(&process->analysis_uuid_state);
        uint64_t second = win_uuid_splitmix64(&process->analysis_uuid_state);
        for (unsigned i = 0u; i < 8u; ++i) {
            uuid[i] = (uint8_t)(first >> (i * 8u));
            uuid[i + 8u] = (uint8_t)(second >> (i * 8u));
        }
        ++process->analysis_uuid_cursor;
    } else {
#if defined(_WIN32)
    if (BCryptGenRandom(NULL, uuid, 16u, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return 0;
#else
    FILE *source = fopen("/dev/urandom", "rb");
    if (!source) return 0;
    size_t read = fread(uuid, 1u, 16u, source);
    fclose(source);
    if (read != 16u) return 0;
#endif
    }
    uuid[7] = (uint8_t)((uuid[7] & 0x0fu) | 0x40u);
    uuid[8] = (uint8_t)((uuid[8] & 0x3fu) | 0x80u);
    return 1;
}

static void win_uuid_format(const uint8_t uuid[16], char *text, int ole)
{
    const char *digits = ole ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t offset = 0u;
    if (ole) text[offset++] = '{';
    for (size_t i = 0u; i < sizeof(win_uuid_order); ++i) {
        if (i == 4u || i == 6u || i == 8u || i == 10u) text[offset++] = '-';
        text[offset++] = digits[uuid[win_uuid_order[i]] >> 4u];
        text[offset++] = digits[uuid[win_uuid_order[i]] & 0x0fu];
    }
    if (ole) text[offset++] = '}';
    text[offset] = '\0';
}

static int win_uuid_nibble(uint16_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (uint16_t)(c | 0x20u);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static int win_uuid_parse_ole(const uint16_t *text, uint8_t uuid[16])
{
    if (*text++ != '{') return 0;
    for (size_t i = 0u; i < sizeof(win_uuid_order); ++i) {
        if ((i == 4u || i == 6u || i == 8u || i == 10u) && *text++ != '-') return 0;
        int high = win_uuid_nibble(*text++);
        int low = win_uuid_nibble(*text++);
        if (high < 0 || low < 0) return 0;
        uuid[win_uuid_order[i]] = (uint8_t)((high << 4u) | low);
    }
    return text[0] == '}' && text[1] == 0u;
}

static int win_ole_registered_guid(xxemul_windows *process, uint16_t path[WIN_REG_PATH], uint8_t uuid[16])
{
    static const uint16_t suffix[] = {'\\', 'C', 'L', 'S', 'I', 'D', 0};
    size_t length = 0u;
    while (path[length] && path[length] != '\\') ++length;
    if (!length || path[length] || length >= WIN_REG_NAME) return 0;
    memcpy(path + length, suffix, sizeof(suffix));
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    win_registry *registry = &(win_registry_one(owner) ? owner : process)->registry;
    int key = 0; /* HKEY_CLASSES_ROOT */
    if (win_registry_find_path(registry, path, 0, 0, &key)) return 0;
    for (size_t i = 0u; i < registry->value_count; ++i) {
        const win_reg_value *value = &registry->values[i];
        if (value->key != (uint32_t)key || value->name[0] || value->type != 1u || value->size != WIN_OLE_GUID_TEXT_LENGTH * 2u) continue;
        uint16_t registered[WIN_OLE_GUID_TEXT_LENGTH];
        for (size_t j = 0u; j < WIN_OLE_GUID_TEXT_LENGTH; ++j) registered[j] = win_le16(value->data + j * 2u);
        return win_uuid_parse_ole(registered, uuid);
    }
    return 0;
}

static xxemul_status win_ole_guid_parsed(xxemul_windows *process, const uint64_t *args, uint64_t *result, int clsid)
{
    uint8_t uuid[16] = {0};
    if (!args[1]) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (args[0]) {
        uint16_t text[WIN_REG_PATH];
        uint32_t error = win_reg_name(process, args[0], 1, text, WIN_REG_PATH, 0);
        if (error == 998u) return XXEMUL_STATUS_ADDRESS_FAULT;
        size_t length = 0u;
        if (!error) while (text[length]) ++length;
        if (length != WIN_OLE_GUID_TEXT_LENGTH - 1u || !win_uuid_parse_ole(text, uuid)) {
            if (!clsid) *result = length == WIN_OLE_GUID_TEXT_LENGTH - 1u ? 0x800401f4u : 0x80070057u;
            else if (!error && length && text[0] != '{') {
                if (!win_ole_registered_guid(process, text, uuid)) {
                    memset(uuid, 0, sizeof(uuid));
                    *result = 0x800401f3u; /* CO_E_CLASSSTRING */
                }
            } else {
                *result = 0x800401f3u;
                return XXEMUL_STATUS_OK;
            }
            if (!clsid) return XXEMUL_STATUS_OK;
        }
    }
    return win_write(process, args[1], uuid, sizeof(uuid)) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_ole_guid_string(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t uuid[16];
    char text[WIN_OLE_GUID_TEXT_LENGTH];
    if ((int32_t)args[2] < (int32_t)sizeof(text)) return XXEMUL_STATUS_OK;
    if (!args[0] || !args[1] || !win_read(process, args[0], uuid, sizeof(uuid))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!xxemul_windows_memory_access(process, args[1], sizeof(text) * 2u, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_uuid_format(uuid, text, 1);
    if (!win_write_wide(process, args[1], text, sizeof(text))) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = sizeof(text);
    return XXEMUL_STATUS_OK;
}

static uint64_t win_ole_task_alloc(xxemul_windows *process, uint64_t size)
{
    uint64_t address = win_heap_alloc(process, size);
    if (address) win_find_allocation(process, address)->heap_owner = WIN_OLE_TASK_MEM_OWNER;
    return address;
}

static void win_ole_task_free(xxemul_windows *process, uint64_t address)
{
    win_allocation *entry = win_find_allocation(process, address);
    if (entry && entry->heap_owner == WIN_OLE_TASK_MEM_OWNER) win_allocation_release(process, entry);
}

static xxemul_status win_ole_guid_allocated(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    if (!args[1]) {
        *result = 0x80004003u; /* E_POINTER */
        return XXEMUL_STATUS_OK;
    }
    if (!win_store(process, args[1], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t address = win_ole_task_alloc(process, WIN_OLE_GUID_TEXT_LENGTH * 2u);
    if (!address) {
        *result = 0x8007000eu; /* E_OUTOFMEMORY */
        return XXEMUL_STATUS_OK;
    }
    const uint64_t format_args[] = {args[0], address, WIN_OLE_GUID_TEXT_LENGTH};
    uint64_t characters = 0u;
    xxemul_status status = win_ole_guid_string(process, format_args, &characters);
    if (status != XXEMUL_STATUS_OK || !win_store(process, args[1], width, address)) {
        win_ole_task_free(process, address);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_ole_progid_from_clsid(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t uuid[16];
    if (!args[0] || !args[1]) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, args[0], uuid, sizeof(uuid)) || !win_store(process, args[1], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;

    char guid[WIN_OLE_GUID_TEXT_LENGTH];
    char key_text[WIN_REG_PATH];
    uint16_t path[WIN_REG_PATH];
    win_uuid_format(uuid, guid, 1);
    int length = snprintf(key_text, sizeof(key_text), "Software\\Classes\\CLSID\\%s\\ProgID", guid);
    if (length < 0 || (size_t)length >= sizeof(key_text)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0u; i <= (size_t)length; ++i) path[i] = (uint8_t)key_text[i];

    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    win_registry *registry = &(win_registry_one(owner) ? owner : process)->registry;
    for (int root = 0; root <= 2; ++root) { /* HKCR, HKCU, HKLM */
        const uint16_t *subkey = root == 0 ? path + sizeof("Software\\Classes\\") - 1u : path;
        int key = root;
        if (win_registry_find_path(registry, subkey, 0, 0, &key)) continue;
        for (size_t i = 0u; i < registry->value_count; ++i) {
            const win_reg_value *value = &registry->values[i];
            if (value->key != (uint32_t)key || value->name[0]) continue;
            if (value->type != 1u || !value->size || value->size % 2u) {
                *result = 0x80040150u; /* REGDB_E_READREGDB */
                return XXEMUL_STATUS_OK;
            }
            const size_t size = value->size;
            const size_t trailing = win_le16(value->data + size - 2u) ? 2u : 0u;
            uint64_t address = win_ole_task_alloc(process, size + trailing);
            if (!address) {
                *result = 0x8007000eu; /* E_OUTOFMEMORY */
                return XXEMUL_STATUS_OK;
            }
            if (!win_write(process, address, value->data, size) || (trailing && !win_store(process, address + size, 2u, 0u)) ||
                !win_store(process, args[1], width, address)) {
                win_ole_task_free(process, address);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            return XXEMUL_STATUS_OK;
        }
    }
    *result = 0x80040154u; /* REGDB_E_CLASSNOTREG */
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_uuid_string(xxemul_windows *process, uint64_t address, uint64_t output, uint64_t *result)
{
    uint8_t uuid[16] = {0};
    char text[WIN_RPC_UUID_TEXT_LENGTH];
    if (!output) {
        *result = 87u; /* RPC_S_INVALID_ARG */
        return XXEMUL_STATUS_OK;
    }
    if (address && !win_read(process, address, uuid, sizeof(uuid))) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_uuid_format(uuid, text, 0);
    uint64_t string = win_heap_alloc(process, sizeof(text) * 2u);
    if (!string) {
        *result = 14u; /* RPC_S_OUT_OF_MEMORY */
        return XXEMUL_STATUS_OK;
    }
    win_allocation *entry = win_find_allocation(process, string);
    if (!win_write_wide(process, string, text, sizeof(text)) || !win_store(process, output, win_word_size(process->emulator), string)) {
        win_allocation_release(process, entry);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    entry->heap_owner = WIN_RPC_STRING_OWNER;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_rpc_string_free(xxemul_windows *process, uint64_t output, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t string;
    if (!output) {
        *result = 87u; /* RPC_S_INVALID_ARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_load(process, output, width, &string)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!string) return XXEMUL_STATUS_OK;
    win_allocation *entry = win_find_allocation(process, string);
    if (!entry || entry->heap_owner != WIN_RPC_STRING_OWNER) {
        *result = 87u; /* RPC_S_INVALID_ARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_store(process, output, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_allocation_release(process, entry);
    return XXEMUL_STATUS_OK;
}

static int win_uuid_api(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result, xxemul_status *status)
{
    if (win_equal(name, "UuidCreate")) {
        uint8_t uuid[16];
        *status = XXEMUL_STATUS_OK;
        if (!args[0]) *result = 87u;
        else if (!win_uuid_generate(process, uuid)) *result = 1739u; /* RPC_S_UUID_NO_ADDRESS */
        else if (!win_write(process, args[0], uuid, sizeof(uuid))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (win_equal(name, "UuidToStringW")) *status = win_uuid_string(process, args[0], args[1], result);
    else if (win_equal(name, "RpcStringFreeW")) *status = win_rpc_string_free(process, args[0], result);
    else return 0;
    return 1;
}
