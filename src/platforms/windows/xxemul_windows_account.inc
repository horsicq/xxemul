/* The process token describes a modeled local account, independent of the host. */
static const char win_guest_account_name[] = "Default";
static const uint8_t win_guest_account_name_wide[] = {'D', 0, 'e', 0, 'f', 0, 'a', 0, 'u', 0, 'l', 0, 't', 0, 0, 0};
static const uint8_t win_guest_account_sid[] = {
    1u, 5u, 0u, 0u, 0u, 0u, 0u, 5u,
    21u, 0u, 0u, 0u, 1u, 0u, 0u, 0u, 1u, 0u, 0u, 0u, 1u, 0u, 0u, 0u, 0xe8u, 0x03u, 0u, 0u
};
/* BUILTIN Users (S-1-5-32-545). */
static const uint8_t win_guest_users_sid[] = {1u, 2u, 0u, 0u, 0u, 0u, 0u, 5u, 32u, 0u, 0u, 0u, 0x21u, 2u, 0u, 0u};
/* BUILTIN Administrators (S-1-5-32-544). */
static const uint8_t win_guest_administrators_sid[] = {1u, 2u, 0u, 0u, 0u, 0u, 0u, 5u, 32u, 0u, 0u, 0u, 0x20u, 2u, 0u, 0u};
#define WIN_ALLOCATED_SID_OWNER (UINT64_MAX - 4u)

static xxemul_status win_account_get_name(xxemul_windows *process, const uint64_t *arg, int user, int wide, uint64_t *result)
{
    const char *name = user ? win_guest_account_name : "CXEMUL";
    size_t size = strlen(name) + 1u;
    uint8_t bytes[16] = {0};
    uint64_t capacity;
    if (!arg[1] || !win_load(process, arg[1], 4u, &capacity)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[0] || capacity < size) {
        if (!win_store(process, arg[1], 4u, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        process->last_error = user ? 122u : 111u;
        return XXEMUL_STATUS_OK;
    }
    if (wide) for (size_t i = 0u; i < size; ++i) bytes[i * 2u] = (uint8_t)name[i];
    if (!win_write(process, arg[0], wide ? (const void *)bytes : (const void *)name, wide ? size * 2u : size) ||
        !win_store(process, arg[1], 4u, user ? size : size - 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_account_wnet_get_user(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    const size_t required = sizeof(win_guest_account_name);
    uint64_t name_start = 0u, capacity;
    if (arg[0] && !win_load(process, arg[0], wide ? 2u : 1u, &name_start)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (name_start) {
        *result = 2250u; /* ERROR_NOT_CONNECTED */
        return XXEMUL_STATUS_OK;
    }
    if (!arg[2] || !win_load(process, arg[2], 4u, &capacity)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (capacity < required) {
        if (!win_store(process, arg[2], 4u, required)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 234u; /* ERROR_MORE_DATA */
        return XXEMUL_STATUS_OK;
    }
    if (!arg[1] || !win_write(process, arg[1], wide ? (const void *)win_guest_account_name_wide : (const void *)win_guest_account_name,
                            wide ? sizeof(win_guest_account_name_wide) : required)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 0u; /* NO_ERROR */
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_account_token_information(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const int administrator = process->emulator->windows_guest_administrator;
    const int groups = arg[1] == 2u;
    const int elevation = arg[1] == 20u;
    const size_t count = groups && administrator ? 2u : 1u;
    const size_t sid_size = groups ? sizeof(win_guest_users_sid) : sizeof(win_guest_account_sid);
    const size_t entries_offset = groups ? width : 0u;
    const size_t sid_offset = entries_offset + 2u * width * count;
    const size_t size = elevation ? 4u : sid_offset + sid_size * count;
    if (!arg[4] || !win_store(process, arg[4], 4u, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[2] || arg[3] < size) {
        process->last_error = 122u; /* ERROR_INSUFFICIENT_BUFFER */
        return XXEMUL_STATUS_OK;
    }
    if (!xxemul_windows_memory_access(process, arg[2], size, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (elevation) {
        if (!win_store(process, arg[2], 4u, (uint32_t)administrator)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        const uint8_t *sids[] = {groups ? win_guest_users_sid : win_guest_account_sid, win_guest_administrators_sid};
        if (groups && !win_store(process, arg[2], width, count)) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (size_t i = 0u; i < count; ++i) {
            const uint64_t entry = arg[2] + entries_offset + 2u * width * i;
            const uint64_t address = arg[2] + sid_offset + sid_size * i;
            if (!win_store(process, entry, width, address) ||
                !win_store(process, entry + width, width, groups ? 7u : 0u) ||
                !win_write(process, address, sids[i], sid_size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_account_sid_allocate(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint8_t sid[40] = {1u};
    uint8_t width = win_word_size(process->emulator);
    uint8_t count = (uint8_t)arg[1]; /* nSubAuthorityCount is a BYTE argument. */
    if (count > 8u) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, arg[0], sid + 2u, 6u) || !xxemul_windows_memory_access(process, arg[10], width, 1u, 0))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    sid[1] = count;
    for (unsigned i = 0u; i < sid[1]; ++i) win_put32(sid + 8u + 4u * i, (uint32_t)arg[2u + i]);
    size_t size = 8u + 4u * sid[1];
    uint64_t address = win_heap_alloc(process, size);
    if (!address) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    win_allocation *allocation = win_find_allocation(process, address);
    allocation->heap_owner = WIN_ALLOCATED_SID_OWNER;
    if (!win_write(process, address, sid, size) || !win_store(process, arg[10], width, address)) {
        win_allocation_release(process, allocation);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_account_sid_equal(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint8_t first[68], second[68];
    if (!arg[0] || !arg[1]) return XXEMUL_STATUS_OK;
    if (!win_read(process, arg[0], first, 8u) || !win_read(process, arg[1], second, 8u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (first[0] != 1u || second[0] != 1u || first[1] > 15u || memcmp(first, second, 8u)) return XXEMUL_STATUS_OK;
    size_t size = 4u * first[1];
    if (size && (!win_read(process, arg[0] + 8u, first + 8u, size) || !win_read(process, arg[1] + 8u, second + 8u, size)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = memcmp(first + 8u, second + 8u, size) == 0;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_account_lookup_sid(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    static const char domain[] = "CXEMUL";
    static const uint8_t wide_domain[] = {'C', 0, 'X', 0, 'E', 0, 'M', 0, 'U', 0, 'L', 0, 0, 0};
    uint8_t sid[sizeof(win_guest_account_sid)];
    uint64_t name_capacity, domain_capacity;
    if (!arg[1] || !win_read(process, arg[1], sid, 8u) ||
        !win_load(process, arg[3], 4u, &name_capacity) || !win_load(process, arg[5], 4u, &domain_capacity))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (sid[1] == win_guest_account_sid[1] && !win_read(process, arg[1] + 8u, sid + 8u, sizeof(sid) - 8u))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arg[0] || sid[1] != win_guest_account_sid[1] || memcmp(sid, win_guest_account_sid, sizeof(sid))) {
        process->last_error = 1332u; /* ERROR_NONE_MAPPED */
        return XXEMUL_STATUS_OK;
    }
    if (!arg[2] || !arg[4] || name_capacity < sizeof(win_guest_account_name) || domain_capacity < sizeof(domain)) {
        if (!win_store(process, arg[3], 4u, sizeof(win_guest_account_name)) || !win_store(process, arg[5], 4u, sizeof(domain)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        process->last_error = 122u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_write(process, arg[2], wide ? (const void *)win_guest_account_name_wide : (const void *)win_guest_account_name,
                   wide ? sizeof(win_guest_account_name_wide) : sizeof(win_guest_account_name)) ||
        !win_write(process, arg[4], wide ? (const void *)wide_domain : (const void *)domain, wide ? sizeof(wide_domain) : sizeof(domain)) ||
        !win_store(process, arg[3], 4u, sizeof(win_guest_account_name) - 1u) || !win_store(process, arg[5], 4u, sizeof(domain) - 1u) ||
        !win_store(process, arg[6], 4u, 1u)) /* SidTypeUser */
        return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}
