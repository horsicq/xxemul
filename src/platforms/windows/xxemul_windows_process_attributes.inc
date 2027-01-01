/* SPDX-License-Identifier: MIT */

/* Process attribute lists. A list has the size that Windows asks for:
 * a header of 20 or 24 bytes, then three words per attribute. */
#define WIN_ATTRIBUTE_LIST_MARK UINT32_C(0x54415858)
#define WIN_ATTRIBUTE_PARENT UINT32_C(0x20000)
#define WIN_ATTRIBUTE_HANDLES UINT32_C(0x20002)

static uint32_t win_attribute_header(uint8_t width)
{
    return width == 8u ? 24u : 20u;
}

/* The entry of an attribute and the numbers in the header. */
static int win_attribute_list_read(xxemul_windows *process, uint64_t list, uint64_t *capacity, uint64_t *count)
{
    uint64_t mark;
    return win_load(process, list, 4u, &mark) && mark == WIN_ATTRIBUTE_LIST_MARK && win_load(process, list + 4u, 4u, capacity) &&
           win_load(process, list + 8u, 4u, count) && *count <= *capacity && *capacity <= 64u;
}

static int win_attribute_find(xxemul_windows *process, uint64_t list, uint64_t attribute, uint64_t *value, uint64_t *size)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t capacity, count, id;
    if (!list || !win_attribute_list_read(process, list, &capacity, &count)) return 0;
    for (uint64_t i = 0u; i < count; ++i) {
        const uint64_t entry = list + win_attribute_header(width) + i * 3u * width;
        if (!win_load(process, entry, width, &id)) return 0;
        if (id == attribute) return win_load(process, entry + width, width, size) && win_load(process, entry + 2u * width, width, value);
    }
    return 0;
}

static xxemul_status win_attribute_list_initialize(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint32_t count = (uint32_t)arg[1], needed = win_attribute_header(width) + count * 3u * width;
    uint64_t given;
    if ((uint32_t)arg[2] || count > 64u) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_load(process, arg[3], width, &given) || !win_store(process, arg[3], width, needed)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[0] || given < needed) {
        process->last_error = 122u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_store(process, arg[0], 4u, WIN_ATTRIBUTE_LIST_MARK) || !win_store(process, arg[0] + 4u, 4u, count) ||
        !win_store(process, arg[0] + 8u, 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_attribute_list_update(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t attribute = arg[2], size = arg[4];
    uint64_t capacity, count, value, old;
    int fits;
    switch (attribute) {
        case WIN_ATTRIBUTE_PARENT: case 0x2000au: fits = size == width; break; /* parent process, console reference */
        case WIN_ATTRIBUTE_HANDLES: fits = size && size % width == 0u; break;
        case 0x20004u: fits = size == 2u; break; /* preferred node */
        case 0x20007u: fits = size == 4u || size == 8u || size == 16u; break; /* mitigation policy */
        case 0x2000bu: case 0x2000eu: case 0x2000fu: case 0x60001u: fits = size == 4u; break; /* child process, app container, desktop app policies */
        case 0x2000du: fits = size && size % width == 0u; break; /* jobs */
        case 0x30003u: fits = size == (width == 8u ? 16u : 12u); break; /* group affinity */
        default: process->last_error = 50u; return XXEMUL_STATUS_OK;
    }
    if (!win_attribute_list_read(process, arg[0], &capacity, &count) || (uint32_t)arg[1] || arg[5]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (win_attribute_find(process, arg[0], attribute, &value, &old)) {
        process->last_error = 698u;
        return XXEMUL_STATUS_OK;
    }
    if (!fits || count == capacity) {
        process->last_error = fits ? 31u : 24u;
        return XXEMUL_STATUS_OK;
    }
    const uint64_t entry = arg[0] + win_attribute_header(width) + count * 3u * width;
    if (!win_store(process, entry, width, attribute) || !win_store(process, entry + width, width, size) ||
        !win_store(process, entry + 2u * width, width, arg[3]) || !win_store(process, arg[0] + 8u, 4u, count + 1u))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

/* A handle list names the only handles that a child inherits. */
static int win_attribute_allows_handle(xxemul_windows *process, uint64_t list, uint64_t handle)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t values, size, item;
    if (handle < 0x100u || !win_attribute_find(process, list, WIN_ATTRIBUTE_HANDLES, &values, &size)) return 1;
    for (uint64_t at = 0u; at < size; at += width)
        if (win_load(process, values + at, width, &item) && item == handle) return 1;
    return 0;
}

/* NtOpenProcessToken, NtOpenThreadToken and NtQueryInformationToken. */
static xxemul_status win_nt_token_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    const uint32_t last_error = process->last_error;
    xxemul_status status = XXEMUL_STATUS_OK;
    uint64_t value = 0u;
    if (win_equal(name, "NtOpenThreadToken")) {
        *result = win_is_current_thread_handle(process, arg[0], win_word_size(process->emulator)) ? UINT32_C(0xc000007c) : UINT32_C(0xc0000008);
        return XXEMUL_STATUS_OK;
    }
    win_api api = {0};
    (void)win_copy(api.module, sizeof(api.module), "advapi32.dll");
    const int open = win_equal(name, "NtOpenProcessToken");
    if (!open && arg[1] != 1u && arg[1] != 2u && arg[1] != 20u) {
        *result = UINT32_C(0xc0000003); /* STATUS_INVALID_INFO_CLASS */
        return XXEMUL_STATUS_OK;
    }
    (void)win_copy(api.name, sizeof(api.name), open ? "OpenProcessToken" : "GetTokenInformation");
    process->last_error = 0u;
    status = win_call(process, &api, arg, &value);
    *result = value ? 0u : process->last_error == 122u ? UINT32_C(0xc0000023) : win_nt_status(process->last_error);
    process->last_error = last_error;
    return status;
}
