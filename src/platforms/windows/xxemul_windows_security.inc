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

typedef struct {
    const char *alias;
    const char *sid;
} win_sddl_alias;

static int win_sddl_sid_text(const char *text, size_t length, uint8_t *sid, size_t *sid_size)
{
    const char *at = text, *end = text + length;
    uint64_t authority = 0u;
    uint32_t values[15];
    size_t count = 0u, i;
    if (length < 4u || (at[0] != 'S' && at[0] != 's') || at[1] != '-') return 0;
    at += 2;
    /* Revision is one decimal byte (normally 1). */
    if (at >= end || *at < '0' || *at > '9') return 0;
    {
        uint32_t revision = 0u;
        while (at < end && *at >= '0' && *at <= '9') {
            revision = revision * 10u + (uint32_t)(*at - '0');
            if (revision > 255u) return 0;
            ++at;
        }
        if (*at++ != '-' || !revision) return 0;
        sid[0] = (uint8_t)revision;
    }
    /* Identifier authority: decimal or hexadecimal up to 48 bits. */
    if (at + 2u <= end && at[0] == '0' && (at[1] == 'x' || at[1] == 'X')) {
        at += 2;
        if (at >= end) return 0;
        while (at < end && ((*at >= '0' && *at <= '9') || (*at >= 'a' && *at <= 'f') || (*at >= 'A' && *at <= 'F'))) {
            unsigned digit = (unsigned)(*at <= '9' ? *at - '0' : (*at >= 'a' ? *at - 'a' + 10 : *at - 'A' + 10));
            if (authority > (UINT64_MAX >> 4)) return 0;
            authority = (authority << 4) | digit;
            if (authority > UINT64_C(0xffffffffffff)) return 0;
            ++at;
        }
    } else {
        if (at >= end || *at < '0' || *at > '9') return 0;
        while (at < end && *at >= '0' && *at <= '9') {
            authority = authority * 10u + (uint64_t)(*at - '0');
            if (authority > UINT64_C(0xffffffffffff)) return 0;
            ++at;
        }
    }
    for (i = 0u; i < 6u; ++i) sid[2u + i] = (uint8_t)(authority >> (8u * (5u - i)));
    while (at < end && *at == '-') {
        uint32_t value = 0u;
        int digits = 0;
        ++at;
        if (count >= 15u || at >= end || *at < '0' || *at > '9') return 0;
        while (at < end && *at >= '0' && *at <= '9') {
            uint32_t digit = (uint32_t)(*at - '0');
            if (value > (UINT32_MAX - digit) / 10u) return 0;
            value = value * 10u + digit;
            digits = 1;
            ++at;
        }
        if (!digits) return 0;
        values[count++] = value;
    }
    if (!count || at != end) return 0;
    sid[1] = (uint8_t)count;
    for (i = 0u; i < count; ++i) win_put32(sid + 8u + 4u * i, values[i]);
    *sid_size = 8u + 4u * count;
    return 1;
}

static int win_sddl_parse_sid(const char *text, size_t length, uint8_t *sid, size_t *sid_size)
{
    static const win_sddl_alias aliases[] = {
        {"WD", "S-1-1-0"}, {"SY", "S-1-5-18"}, {"BA", "S-1-5-32-544"}, {"BU", "S-1-5-32-545"},
        {"BG", "S-1-5-32-546"}, {"AU", "S-1-5-11"}, {"AN", "S-1-5-7"}, {"IU", "S-1-5-4"},
        {"SU", "S-1-5-6"}, {"LS", "S-1-5-19"}, {"NS", "S-1-5-20"}, {"CO", "S-1-3-0"},
        {"CG", "S-1-3-1"}, {"OW", "S-1-3-4"}
    };
    size_t i;
    if (length == 2u) {
        for (i = 0u; i < sizeof(aliases) / sizeof(aliases[0]); ++i)
            if ((text[0] == aliases[i].alias[0] || text[0] == aliases[i].alias[0] + 32) &&
                (text[1] == aliases[i].alias[1] || text[1] == aliases[i].alias[1] + 32))
                return win_sddl_sid_text(aliases[i].sid, strlen(aliases[i].sid), sid, sid_size);
        return 0;
    }
    return win_sddl_sid_text(text, length, sid, sid_size);
}

static int win_sddl_number(const char **cursor, const char *end, uint32_t *value)
{
    const char *at = *cursor;
    uint64_t result = 0u;
    if (at + 2u <= end && at[0] == '0' && (at[1] == 'x' || at[1] == 'X')) {
        at += 2;
        if (at >= end) return 0;
        while (at < end && ((*at >= '0' && *at <= '9') || (*at >= 'a' && *at <= 'f') || (*at >= 'A' && *at <= 'F'))) {
            unsigned digit = (unsigned)(*at <= '9' ? *at - '0' : (*at >= 'a' ? *at - 'a' + 10 : *at - 'A' + 10));
            result = (result << 4) | digit;
            if (result > UINT32_MAX) return 0;
            ++at;
        }
    } else {
        if (at >= end || *at < '0' || *at > '9') return 0;
        while (at < end && *at >= '0' && *at <= '9') {
            result = result * 10u + (uint64_t)(*at - '0');
            if (result > UINT32_MAX) return 0;
            ++at;
        }
    }
    if (result > UINT32_MAX) return 0;
    *value = (uint32_t)result;
    *cursor = at;
    return 1;
}

static int win_sddl_rights(const char *text, size_t length, uint32_t *mask)
{
    static const win_sddl_alias rights[] = {
        {"GA", "10000000"}, {"GR", "80000000"}, {"GW", "40000000"}, {"GX", "20000000"},
        {"RC", "00020000"}, {"SD", "00010000"}, {"WD", "00040000"}, {"WO", "00080000"},
        {"FA", "001f01ff"}, {"FR", "00120089"}, {"FW", "00120116"}, {"FX", "001200a0"},
        {"KA", "000f003f"}, {"KR", "00020019"}, {"KW", "00020006"}, {"KX", "00020019"}
    };
    size_t i;
    if (!length) return 0;
    if (length > 2u && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        const char *cursor = text + 2u, *end = text + length;
        return win_sddl_number(&cursor, end, mask) && cursor == end;
    }
    if (length % 2u) return 0;
    *mask = 0u;
    for (i = 0u; i < length; i += 2u) {
        size_t j;
        int found = 0;
        for (j = 0u; j < sizeof(rights) / sizeof(rights[0]); ++j) {
            if ((text[i] == rights[j].alias[0] || text[i] == rights[j].alias[0] + 32) &&
                (text[i + 1u] == rights[j].alias[1] || text[i + 1u] == rights[j].alias[1] + 32)) {
                const char *hex = rights[j].sid;
                uint32_t value = 0u;
                for (size_t k = 0u; k < 8u; ++k) {
                    unsigned digit = (unsigned)(hex[k] <= '9' ? hex[k] - '0' : hex[k] - 'a' + 10);
                    value = (value << 4) | digit;
                }
                *mask |= value;
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

static int win_sddl_ace_flags(const char *text, size_t length, uint8_t *flags)
{
    static const win_sddl_alias names[] = {
        {"CI", "02"}, {"OI", "01"}, {"NP", "04"}, {"IO", "08"}, {"ID", "10"}, {"SA", "40"}, {"FA", "80"}
    };
    size_t i;
    if (length % 2u) return 0;
    *flags = 0u;
    for (i = 0u; i < length; i += 2u) {
        size_t j;
        int found = 0;
        for (j = 0u; j < sizeof(names) / sizeof(names[0]); ++j) {
            if (text[i] == names[j].alias[0] && text[i + 1u] == names[j].alias[1]) {
                uint32_t value = 0u;
                const char *hex = names[j].sid;
                value = (uint32_t)((hex[0] <= '9' ? hex[0] - '0' : hex[0] - 'a' + 10) << 4);
                value |= (uint32_t)(hex[1] <= '9' ? hex[1] - '0' : hex[1] - 'a' + 10);
                *flags |= (uint8_t)value;
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

static int win_sddl_append_ace(uint8_t **list, size_t *used, size_t *capacity, const char *ace, size_t length)
{
    const char *field_start[6];
    size_t field_length[6], field_count = 0u, start = 0u, i;
    uint8_t type = 0u, flags = 0u, sid[68];
    uint32_t mask = 0u, size;
    size_t sid_size = 0u;
    for (i = 0u; i <= length; ++i) {
        if (i == length || ace[i] == ';') {
            if (field_count >= 6u) return 0;
            field_start[field_count] = ace + start;
            field_length[field_count] = i - start;
            ++field_count;
            start = i + 1u;
        }
    }
    if (field_count != 6u) return 0;
    if (field_length[0] == 1u && (field_start[0][0] == 'A' || field_start[0][0] == 'a')) type = 0u;
    else if (field_length[0] == 1u && (field_start[0][0] == 'D' || field_start[0][0] == 'd')) type = 1u;
    else return 0;
    if (!win_sddl_ace_flags(field_start[1], field_length[1], &flags)) return 0;
    if (!win_sddl_rights(field_start[2], field_length[2], &mask)) return 0;
    if (field_length[3] || field_length[4]) return 0; /* object ACE GUIDs are not modeled */
    if (!win_sddl_parse_sid(field_start[5], field_length[5], sid, &sid_size)) return 0;
    size = (uint32_t)(8u + sid_size);
    if (*used + size > 65527u) return 0;
    if (*used + size > *capacity) {
        size_t next = *capacity ? *capacity * 2u : 256u;
        uint8_t *grown;
        while (next < *used + size) next *= 2u;
        grown = (uint8_t *)realloc(*list, next);
        if (!grown) return 0;
        *list = grown;
        *capacity = next;
    }
    (*list)[*used] = type;
    (*list)[*used + 1u] = flags;
    win_put16(*list + *used + 2u, (uint16_t)size);
    win_put32(*list + *used + 4u, mask);
    memcpy(*list + *used + 8u, sid, sid_size);
    *used += size;
    return 1;
}

static xxemul_status win_security_from_sddl(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    char text[4096];
    const char *cursor, *end;
    uint8_t *dacl = NULL, *sacl = NULL, owner[68], group[68];
    size_t dacl_used = 0u, sacl_used = 0u, dacl_capacity = 0u, sacl_capacity = 0u;
    size_t owner_size = 0u, group_size = 0u, total;
    uint64_t offset;
    uint16_t ace_count_dacl = 0u, ace_count_sacl = 0u;
    uint16_t control = 0x8000u; /* SE_SELF_RELATIVE */
    uint32_t dacl_offset = 0u, sacl_offset = 0u, owner_offset = 0u, group_offset = 0u;
    uint8_t *descriptor = NULL;
    xxemul_status status = XXEMUL_STATUS_OK;
    int failed = 0;
    *result = 0u;
    if ((uint32_t)arg[1] != 1u) {
        process->last_error = 1305u; /* ERROR_UNKNOWN_REVISION */
        return XXEMUL_STATUS_OK;
    }
    if (!arg[0] || !arg[2] || !win_guest_string(process, arg[0], text, sizeof(text), wide))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!xxemul_windows_memory_access(process, arg[2], win_word_size(process->emulator), 1u, 0))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arg[3] && !xxemul_windows_memory_access(process, arg[3], 4u, 1u, 0))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    cursor = text;
    end = text + strlen(text);
    while (cursor < end && !failed) {
        char section = *cursor;
        uint16_t section_flags = 0u;
        uint8_t **list = NULL;
        size_t *used = NULL, *capacity = NULL;
        uint16_t *ace_count = NULL;
        uint32_t *component_offset = NULL;
        if (cursor + 1u >= end || cursor[1] != ':') { failed = 1; break; }
        cursor += 2u;
        if (section == 'O' || section == 'o' || section == 'G' || section == 'g') {
            uint8_t *sid = (section == 'O' || section == 'o') ? owner : group;
            size_t *sid_size = (section == 'O' || section == 'o') ? &owner_size : &group_size;
            if (*sid_size) { failed = 1; break; }
            if (cursor + 2u <= end && (*cursor == 'S' || *cursor == 's') && cursor[1] == '-') {
                const char *start = cursor;
                while (cursor < end) {
                    if (cursor + 1u < end && cursor[1] == ':' &&
                        (cursor[0] == 'O' || cursor[0] == 'G' || cursor[0] == 'D' || cursor[0] == 'S' ||
                         cursor[0] == 'o' || cursor[0] == 'g' || cursor[0] == 'd' || cursor[0] == 's')) break;
                    if ((*cursor >= '0' && *cursor <= '9') || *cursor == '-' || *cursor == 'x' || *cursor == 'X' ||
                        (*cursor >= 'a' && *cursor <= 'f') || (*cursor >= 'A' && *cursor <= 'F')) ++cursor;
                    else break;
                }
                if (!win_sddl_sid_text(start, (size_t)(cursor - start), sid, sid_size)) failed = 1;
            } else {
                if (cursor + 2u > end || !win_sddl_parse_sid(cursor, 2u, sid, sid_size)) failed = 1;
                else cursor += 2u;
            }
            continue;
        }
        if (section != 'D' && section != 'd' && section != 'S' && section != 's') { failed = 1; break; }
        if (section == 'D' || section == 'd') {
            list = &dacl; used = &dacl_used; capacity = &dacl_capacity; ace_count = &ace_count_dacl; component_offset = &dacl_offset;
        } else {
            list = &sacl; used = &sacl_used; capacity = &sacl_capacity; ace_count = &ace_count_sacl; component_offset = &sacl_offset;
        }
        while (cursor < end && *cursor != '(' && !failed) {
            if (section == 'D' || section == 'd') {
                if (cursor + 2u <= end && cursor[0] == 'A' && cursor[1] == 'I') { section_flags |= 0x0400u; cursor += 2u; }
                else if (cursor + 2u <= end && cursor[0] == 'A' && cursor[1] == 'R') { section_flags |= 0x0100u; cursor += 2u; }
                else if (*cursor == 'P') { section_flags |= 0x1000u; ++cursor; }
                else failed = 1;
            } else {
                if (cursor + 2u <= end && cursor[0] == 'A' && cursor[1] == 'I') { section_flags |= 0x0800u; cursor += 2u; }
                else if (cursor + 2u <= end && cursor[0] == 'A' && cursor[1] == 'R') { section_flags |= 0x0200u; cursor += 2u; }
                else if (*cursor == 'P') { section_flags |= 0x2000u; ++cursor; }
                else failed = 1;
            }
        }
        control |= section_flags;
        if (cursor < end && *cursor == '(') {
            if (section == 'D' || section == 'd') control |= 0x0004u; /* SE_DACL_PRESENT */
            else control |= 0x0010u; /* SE_SACL_PRESENT */
        } else if (section == 'D' || section == 'd') {
            control |= 0x0004u; /* empty DACL denies access */
        } else {
            control |= 0x0010u;
        }
        while (cursor < end && *cursor == '(' && !failed) {
            const char *start = ++cursor;
            while (cursor < end && *cursor != ')') ++cursor;
            if (cursor >= end) { failed = 1; break; }
            if (!win_sddl_append_ace(list, used, capacity, start, (size_t)(cursor - start))) failed = 1;
            else ++*ace_count;
            ++cursor;
        }
        if (section == 'D' || section == 'd') control &= (uint16_t)~0x0008u; /* not defaulted */
        else control &= (uint16_t)~0x0020u;
        *component_offset = 1u; /* present marker */
    }
    if (!failed && (control & 0x0004u) && !dacl_offset) failed = 1;
    if (failed) {
        process->last_error = 1337u; /* ERROR_INVALID_ACCESS */
        goto done;
    }
    total = 20u;
    if (dacl_offset) dacl_offset = (uint32_t)total, total += 8u + dacl_used;
    if (sacl_offset) sacl_offset = (uint32_t)total, total += 8u + sacl_used;
    if (owner_size) owner_offset = (uint32_t)total, total += owner_size;
    if (group_size) group_offset = (uint32_t)total, total += group_size;
    if (total > 65535u) {
        process->last_error = 1337u;
        goto done;
    }
    descriptor = (uint8_t *)calloc(1u, total);
    if (!descriptor) {
        process->last_error = 8u;
        goto done;
    }
    descriptor[0] = 1u;
    win_put16(descriptor + 2u, control);
    win_put32(descriptor + 4u, owner_offset);
    win_put32(descriptor + 8u, group_offset);
    win_put32(descriptor + 12u, sacl_offset);
    win_put32(descriptor + 16u, dacl_offset);
    if (dacl_offset) {
        win_put16(descriptor + dacl_offset, 2u);
        win_put16(descriptor + dacl_offset + 2u, (uint16_t)(8u + dacl_used));
        win_put16(descriptor + dacl_offset + 4u, ace_count_dacl);
        if (dacl_used) memcpy(descriptor + dacl_offset + 8u, dacl, dacl_used);
    }
    if (sacl_offset) {
        win_put16(descriptor + sacl_offset, 2u);
        win_put16(descriptor + sacl_offset + 2u, (uint16_t)(8u + sacl_used));
        win_put16(descriptor + sacl_offset + 4u, ace_count_sacl);
        if (sacl_used) memcpy(descriptor + sacl_offset + 8u, sacl, sacl_used);
    }
    if (owner_size) memcpy(descriptor + owner_offset, owner, owner_size);
    if (group_size) memcpy(descriptor + group_offset, group, group_size);
    offset = win_heap_alloc(process, total);
    if (!offset) {
        process->last_error = 8u;
        goto done;
    }
    if (!win_write(process, offset, descriptor, total) ||
        !win_store(process, arg[2], win_word_size(process->emulator), offset) ||
        (arg[3] && !win_store(process, arg[3], 4u, (uint32_t)total))) {
        win_allocation_release(process, win_find_allocation(process, offset));
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto done;
    }
    *result = 1u;
done:
    free(descriptor);
    free(dacl);
    free(sacl);
    return status;
}

static xxemul_status win_security_sid_length(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint8_t header[2];
    if (!arg[0] || !win_read(process, arg[0], header, sizeof(header))) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 8u + 4u * (uint64_t)header[1];
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_security_get_dacl(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t header[4];
    uint16_t control;
    uint64_t dacl = 0u;
    uint32_t offset = 0u;
    if (!arg[0] || !win_read(process, arg[0], header, sizeof(header))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (header[0] != 1u) {
        process->last_error = 1305u; /* ERROR_UNKNOWN_REVISION */
        return XXEMUL_STATUS_OK;
    }
    control = win_le16(header + 2u);
    if (control & 0x8000u) {
        if (!win_read(process, arg[0] + 16u, &offset, 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if ((control & 0x0004u) && offset) dacl = arg[0] + offset;
    } else if (control & 0x0004u) {
        if (!win_load(process, arg[0] + 4u * width, width, &dacl)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (arg[1] && !win_store(process, arg[1], 4u, (control & 0x0004u) != 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arg[2] && !win_store(process, arg[2], width, dacl)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arg[3] && !win_store(process, arg[3], 4u, (control & 0x0008u) != 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}
