/* Guest ACLs use the same byte layout at either pointer width. */
static xxemul_status win_security_new_acl(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint32_t count = (uint32_t)arg[0];
    const size_t entry_size = width == 8u ? 48u : 32u;
    const size_t trustee = width == 8u ? 16u : 12u;
    const size_t acl_header = 8u;
    const size_t max_ace_size = 8u + 8u + 15u * 4u;
    const size_t max_ace_bytes = UINT16_MAX - acl_header;
    uint8_t *aces;
    uint16_t ace_count = 0u;
    size_t used = 0u;
    uint64_t acl = 0u;
    xxemul_status status = XXEMUL_STATUS_OK;

    *result = 87u; /* ERROR_INVALID_PARAMETER */
    if (!arg[3]) return XXEMUL_STATUS_OK;
    if (!win_store(process, arg[3], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arg[2]) {
        *result = 120u; /* ERROR_CALL_NOT_IMPLEMENTED: merging an existing ACL */
        return XXEMUL_STATUS_OK;
    }
    if (!count) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (!arg[1] || count > UINT16_MAX) return XXEMUL_STATUS_OK;
    if (!xxemul_windows_memory_access(process, arg[1], count * entry_size, 0u, 0))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    size_t capacity = count * max_ace_size;
    if (capacity > max_ace_bytes) capacity = max_ace_bytes;
    aces = malloc(capacity);
    if (!aces) {
        *result = 8u; /* ERROR_NOT_ENOUGH_MEMORY */
        return XXEMUL_STATUS_OK;
    }

    for (uint32_t i = 0u; i < count; ++i) {
        uint8_t entry[48], sid[68];
        if (!win_read(process, arg[1] + i * entry_size, entry, entry_size)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto done;
        }
        const uint32_t mode = win_le32(entry + 4u);
        const uint32_t flags = win_le32(entry + 8u);
        const size_t sid_field = entry_size - width;
        const uint64_t sid_address = width == 8u ? win_le64(entry + sid_field) : win_le32(entry + sid_field);
        const uint64_t multiple = width == 8u ? win_le64(entry + trustee) : win_le32(entry + trustee);
        if (multiple || win_le32(entry + trustee + width) || win_le32(entry + trustee + width + 4u) ||
            mode == 5u || mode == 6u) {
            *result = 120u; /* Non-SID trustees, impersonation trustees and audit entries. */
            goto done;
        }
        if (mode < 1u || mode > 4u || (flags & ~UINT32_C(0x1f)) || !sid_address) goto done;
        if (!win_read(process, sid_address, sid, 8u)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto done;
        }
        if (sid[0] != 1u || sid[1] > 15u) goto done;
        const size_t sid_size = 8u + sid[1] * 4u;
        if (!win_read(process, sid_address, sid, sid_size)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto done;
        }
        /* There are no existing rights to revoke or inherited ACEs to copy. */
        if (mode == 4u || (flags & 0x10u)) continue;
        const size_t ace_size = 8u + sid_size;
        if (ace_size > capacity - used) goto done;
        uint8_t *ace = aces + used;
        ace[0] = mode == 3u ? 1u : 0u; /* ACCESS_DENIED_ACE_TYPE or ACCESS_ALLOWED_ACE_TYPE */
        ace[1] = (uint8_t)flags;
        win_put16(ace + 2u, (uint16_t)ace_size);
        win_put32(ace + 4u, win_le32(entry));
        memcpy(ace + 8u, sid, sid_size);
        ++ace_count;
        used += ace_size;
    }

    acl = win_heap_alloc(process, acl_header + used);
    if (!acl) {
        *result = 8u;
        goto done;
    }
    uint8_t header[8] = {2u}; /* ACL_REVISION */
    win_put16(header + 2u, (uint16_t)(acl_header + used));
    win_put16(header + 4u, ace_count);
    if (!win_write(process, acl, header, sizeof(header))) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto done;
    }
    uint64_t destination = acl + acl_header;
    for (int type = 1; type >= 0; --type) {
        for (size_t offset = 0u; offset < used;) {
            const uint8_t *ace = aces + offset;
            const size_t size = win_le16(ace + 2u);
            if (ace[0] == type) {
                if (!win_write(process, destination, ace, size)) {
                    status = XXEMUL_STATUS_ADDRESS_FAULT;
                    goto done;
                }
                destination += size;
            }
            offset += size;
        }
    }
    if (!win_store(process, arg[3], width, acl)) status = XXEMUL_STATUS_ADDRESS_FAULT;
    else *result = 0u;

done:
    if (acl && status != XXEMUL_STATUS_OK) win_allocation_release(process, win_find_allocation(process, acl));
    free(aces);
    return status;
}

typedef enum {
    WIN_SECURITY_OWNER = 0,
    WIN_SECURITY_GROUP = 1,
    WIN_SECURITY_DACL = 3
} win_security_field;

static xxemul_status win_security_set_descriptor(xxemul_windows *process, const uint64_t *arg, win_security_field field, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const size_t pointer_offset = ((size_t)field + 1u) * width;
    const int dacl = field == WIN_SECURITY_DACL;
    const uint16_t default_flag = (uint16_t)(1u << field);
    uint8_t header[4];
    if (!win_read(process, arg[0], header, sizeof(header))) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t control = win_le16(header + 2u);
    if (header[0] != 1u) process->last_error = 1305u; /* ERROR_UNKNOWN_REVISION */
    else if (control & 0x8000u) process->last_error = 1338u; /* ERROR_INVALID_SECURITY_DESCR */
    else {
        if (!xxemul_windows_memory_access(process, arg[0] + 2u, 2u, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (dacl) control &= (uint16_t)~0x0004u; /* SE_DACL_PRESENT */
        if (!dacl || (uint32_t)arg[1]) {
            if (!win_store(process, arg[0] + pointer_offset, width, arg[dacl ? 2u : 1u])) return XXEMUL_STATUS_ADDRESS_FAULT;
            control &= (uint16_t)~default_flag;
            if ((uint32_t)arg[dacl ? 3u : 2u]) control |= default_flag;
            if (dacl) control |= 0x0004u;
        }
        if (!win_store(process, arg[0] + 2u, 2u, control)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_security_sid_length(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint8_t header[2];
    if (!arg[0] || !win_read(process, arg[0], header, sizeof(header))) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 8u + 4u * (uint64_t)header[1];
    return XXEMUL_STATUS_OK;
}
