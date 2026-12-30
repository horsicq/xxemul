/* SPDX-License-Identifier: MIT */

#define WIN_LINK_VTABLE UINT64_C(0x9300)
#define WIN_LINK_PERSIST_VTABLE UINT64_C(0x93b0)
#define WIN_LINK_THUNKS UINT64_C(0x9400)
#define WIN_LINK_PATH 260u
#define WIN_LINK_ARGUMENTS 4096u
#define WIN_LINK_LIMIT 32u

#define WIN_LINK_E_NOINTERFACE UINT32_C(0x80004002)
#define WIN_LINK_E_POINTER UINT32_C(0x80004003)
#define WIN_LINK_E_INVALIDARG UINT32_C(0x80070057)
#define WIN_LINK_E_OUTOFMEMORY UINT32_C(0x8007000e)
#define WIN_LINK_E_NOTIMPL UINT32_C(0x80004001)

static const uint8_t win_link_clsid[16] = {1, 0x14, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_link_iid_ansi[16] = {0xee, 0x14, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_link_iid_wide[16] = {0xf9, 0x14, 2, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_link_iid_persist[16] = {0x0c, 1, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_link_iid_persist_file[16] = {0x0b, 1, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_link_abi[] = {3, 1, 1, 5, 2, 2, 3, 2, 3, 2, 3, 2, 2, 2, 2, 2, 4, 3, 3, 3, 2};
static const uint8_t win_link_persist_abi[] = {3, 1, 1, 2, 1, 3, 3, 2, 2};

_Static_assert(WIN_LINK_VTABLE + sizeof(win_link_abi) * 8u <= WIN_LINK_PERSIST_VTABLE &&
                   WIN_LINK_PERSIST_VTABLE + sizeof(win_link_persist_abi) * 8u <= WIN_LINK_THUNKS &&
                   WIN_LINK_THUNKS + (sizeof(win_link_abi) + sizeof(win_link_persist_abi)) * WIN_THUNK_STRIDE <= WIN_LISTBOX_PROC_A_OFFSET,
               "Shell Link guest vtables and thunks must stay inside the COM runtime reservation");
#if defined(_WIN32)
_Static_assert(WIN_TYPELIB_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_LINK_VTABLE, "Shell Link and typelib runtime slots must not overlap");
#endif

struct win_shell_link {
    win_shell_link *next;
    uint64_t address;
    uint32_t references, show, icon_index;
    uint16_t hotkey;
    uint8_t dirty;
    char target[WIN_LINK_PATH * 3u], description[WIN_LINK_PATH * 3u], directory[WIN_LINK_PATH * 3u];
    char arguments[WIN_LINK_ARGUMENTS * 3u], icon[WIN_LINK_PATH * 3u], filename[WIN_LINK_PATH * 3u];
};

static void win_shell_links_destroy(xxemul_windows *process)
{
    while (process->shell_links) {
        win_shell_link *link = process->shell_links;
        process->shell_links = link->next;
        free(link);
    }
}

static int win_link_path(xxemul_windows *process, const char *input, char canonical[WIN_LINK_PATH * 3u], char host[WIN_HOST_PATH_CAPACITY])
{
    uint8_t encoded[WIN_LINK_PATH * 2u];
    uint16_t wide[WIN_LINK_PATH], full[sizeof(process->guest_directory) + WIN_LINK_PATH];
    size_t count = win_path_to_utf16(input, encoded, WIN_LINK_PATH), part;
    if (!count || count == SIZE_MAX || strpbrk(input, "*?")) return 0;
    for (size_t i = 0u; i < count; ++i) wide[i] = win_le16(encoded + i * 2u);
    size_t length = win_full_path_normalize(process->guest_directory, wide, count, full, &part);
    if (length < 3u || length >= WIN_LINK_PATH || (full[0] != 'c' && full[0] != 'C') || full[1] != ':' || full[2] != '\\') return 0;
    return win_path_from_utf16(full, length, canonical, WIN_LINK_PATH * 3u) &&
           win_guest_path(process, canonical, host, WIN_HOST_PATH_CAPACITY);
}

static size_t win_link_encode(const win_shell_link *link, uint8_t *bytes)
{
    /* MS-SHLLINK: local fixed-volume LinkInfo followed by UTF-16 StringData.
     * The LocalBasePath carries the whole guest target and the suffix is empty. */
    enum { HEADER = 76u, INFO_HEADER = 36u, VOLUME = 17u };
    const char *strings[] = {link->description, link->directory, link->arguments, link->icon};
    const uint32_t string_flags[] = {4u, 16u, 32u, 64u};
    const size_t path_bytes = win_path_to_ansi(link->target, NULL, 0u) + 1u;
    const size_t wide_path = win_path_to_utf16(link->target, NULL, 0u) + 1u;
    const size_t suffix_offset = INFO_HEADER + VOLUME + path_bytes;
    const size_t wide_offset = (suffix_offset + 2u) & ~(size_t)1u;
    const size_t info_bytes = wide_offset + (wide_path + 1u) * 2u;
    size_t position = HEADER + info_bytes;
    uint32_t flags = 0x82u; /* HasLinkInfo | IsUnicode */
    uint8_t *info = bytes + HEADER;
    win_put32(bytes, HEADER);
    memcpy(bytes + 4u, win_link_clsid, sizeof(win_link_clsid));
    win_put32(bytes + 56u, link->icon_index);
    win_put32(bytes + 60u, link->show);
    win_put16(bytes + 64u, link->hotkey);
    win_put32(info, (uint32_t)info_bytes);
    win_put32(info + 4u, INFO_HEADER);
    win_put32(info + 8u, 1u); /* VolumeIDAndLocalBasePath */
    win_put32(info + 12u, INFO_HEADER);
    win_put32(info + 16u, INFO_HEADER + VOLUME);
    win_put32(info + 24u, (uint32_t)suffix_offset);
    win_put32(info + 28u, (uint32_t)wide_offset);
    win_put32(info + 32u, (uint32_t)(info_bytes - 2u));
    win_put32(info + INFO_HEADER, VOLUME);
    win_put32(info + INFO_HEADER + 4u, 3u); /* DRIVE_FIXED */
    win_put32(info + INFO_HEADER + 12u, 16u);
    (void)win_path_to_ansi(link->target, (char *)info + INFO_HEADER + VOLUME, path_bytes);
    (void)win_path_to_utf16(link->target, info + wide_offset, wide_path);
    for (size_t field = 0u; field < sizeof(strings) / sizeof(strings[0]); ++field) {
        size_t length = win_path_to_utf16(strings[field], NULL, 0u);
        if (!length) continue;
        flags |= string_flags[field];
        win_put16(bytes + position, (uint16_t)length);
        position += 2u;
        (void)win_path_to_utf16(strings[field], bytes + position, length + 1u);
        position += length * 2u;
    }
    win_put32(bytes + 20u, flags);
    return position + 4u; /* Zero terminal ExtraData block. */
}

static uint32_t win_link_save(xxemul_windows *process, win_shell_link *link, uint64_t filename, int remember)
{
    char input[WIN_LINK_PATH * 3u], canonical[WIN_LINK_PATH * 3u], host[WIN_HOST_PATH_CAPACITY];
    uint8_t bytes[256u + 11u * WIN_LINK_PATH + 2u * WIN_LINK_ARGUMENTS] = {0};
    if (!link->target[0]) return UINT32_C(0x800300fc); /* STG_E_INVALIDNAME */
    if (filename) {
        if (win_guest_path_text(process, filename, input, sizeof(input), 1) != WIN_PATH_OK) return WIN_LINK_E_INVALIDARG;
    } else memcpy(input, link->filename, sizeof(input));
    if (!win_link_path(process, input, canonical, host) || win_equal(host, process->program_path))
        return UINT32_C(0x80030005); /* STG_E_ACCESSDENIED */
    size_t length = win_link_encode(link, bytes);
    if (!win_guest_file_replace(process, host, (const char *)bytes, length)) return UINT32_C(0x8003001d); /* STG_E_WRITEFAULT */
    if (remember) {
        memcpy(link->filename, canonical, strlen(canonical) + 1u);
        link->dirty = 0u;
    }
    return 0u;
}

static unsigned win_link_interface(const uint8_t iid[16])
{
    if (!memcmp(iid, win_rpc_iunknown, 16u) || !memcmp(iid, win_link_iid_ansi, 16u)) return 1u;
    if (!memcmp(iid, win_link_iid_persist, 16u) || !memcmp(iid, win_link_iid_persist_file, 16u)) return 2u;
    if (!memcmp(iid, win_link_iid_wide, 16u)) return 3u;
    return 0u;
}

static uint32_t win_link_publish(xxemul_windows *process, win_shell_link *link, unsigned iface, uint64_t output)
{
    uint8_t width = win_word_size(process->emulator);
    if (!iface) return WIN_LINK_E_NOINTERFACE;
    if (link->references == UINT32_MAX) return WIN_LINK_E_OUTOFMEMORY;
    if (!win_store(process, output, width, link->address + (iface - 1u) * width)) return WIN_LINK_E_POINTER;
    ++link->references;
    return 0u;
}

static void win_link_drop(xxemul_windows *process, win_shell_link **slot)
{
    win_shell_link *link = *slot;
    win_allocation *allocation = win_find_allocation(process, link->address);
    if (allocation) win_allocation_release(process, allocation);
    *slot = link->next;
    free(link);
}

static uint32_t win_shell_create_instance(xxemul_windows *process, const uint64_t *args)
{
    uint8_t clsid[16], iid[16], width = win_word_size(process->emulator);
    if (!args[4] || !win_store(process, args[4], width, 0u)) return WIN_LINK_E_POINTER;
    if (!args[0] || !win_read(process, args[0], clsid, sizeof(clsid)) || memcmp(clsid, win_link_clsid, sizeof(clsid)) ||
        !(args[2] & 1u) || process->emulator->arch != XXEMUL_ARCH_X86)
        return UINT32_C(0x80040154); /* REGDB_E_CLASSNOTREG */
    if (args[1]) return UINT32_C(0x80040110); /* CLASS_E_NOAGGREGATION */
    if (!process->threads[process->thread_current].com_references) return UINT32_C(0x800401f0); /* CO_E_NOTINITIALIZED */
    if (!args[3] || !win_read(process, args[3], iid, sizeof(iid))) return WIN_LINK_E_POINTER;
    unsigned iface = win_link_interface(iid), count = 0u;
    if (!iface) return WIN_LINK_E_NOINTERFACE;
    for (win_shell_link *existing = process->shell_links; existing; existing = existing->next) ++count;
    if (count >= WIN_LINK_LIMIT) return WIN_LINK_E_OUTOFMEMORY;
    win_shell_link *link = calloc(1u, sizeof(*link));
    if (!link) return WIN_LINK_E_OUTOFMEMORY;
    link->address = win_heap_alloc(process, 3u * width);
    if (!link->address) {
        free(link);
        return WIN_LINK_E_OUTOFMEMORY;
    }
    link->show = 1u; /* SW_SHOWNORMAL */
    link->next = process->shell_links;
    process->shell_links = link;
    uint64_t primary = process->runtime_base + WIN_LINK_VTABLE;
    uint64_t persist = process->runtime_base + WIN_LINK_PERSIST_VTABLE;
    uint64_t thunks = process->runtime_base + WIN_LINK_THUNKS;
    for (size_t i = 0u; i < sizeof(win_link_abi); ++i)
        if (!win_store(process, primary + i * width, width, thunks + i * WIN_THUNK_STRIDE)) goto fault;
    for (size_t i = 0u; i < sizeof(win_link_persist_abi); ++i)
        if (!win_store(process, persist + i * width, width, thunks + (sizeof(win_link_abi) + i) * WIN_THUNK_STRIDE)) goto fault;
    if (!win_store(process, link->address, width, primary) ||
        !win_store(process, link->address + width, width, persist) ||
        !win_store(process, link->address + 2u * width, width, primary)) goto fault;
    uint32_t result = win_link_publish(process, link, iface, args[4]);
    if (!result) return 0u;
fault:
    win_link_drop(process, &process->shell_links);
    return WIN_LINK_E_POINTER;
}

static uint32_t win_link_primary_call(xxemul_windows *process, win_shell_link *link, unsigned method, const uint64_t *args)
{
    char input[WIN_LINK_ARGUMENTS * 3u], path[WIN_LINK_PATH * 3u], host[WIN_HOST_PATH_CAPACITY];
    int wide = args[0] != link->address;
    char *destination;
    switch (method) {
        case 7u: destination = link->description; break;
        case 9u: destination = link->directory; break;
        case 11u: destination = link->arguments; break;
        case 17u: destination = link->icon; break;
        case 20u: destination = link->target; break;
        case 13u: link->hotkey = (uint16_t)args[1]; link->dirty = 1u; return 0u;
        case 15u: link->show = args[1] == 3u || args[1] == 7u ? (uint32_t)args[1] : 1u; link->dirty = 1u; return 0u;
        default: return WIN_LINK_E_NOTIMPL;
    }
    size_t units = method == 11u ? WIN_LINK_ARGUMENTS : WIN_LINK_PATH;
    win_path_read read = win_guest_path_text(process, args[1], input, units * 3u, wide);
    if (read == WIN_PATH_BAD_POINTER) return WIN_LINK_E_POINTER;
    if (read != WIN_PATH_OK || win_path_to_utf16(input, NULL, 0u) >= units) return WIN_LINK_E_INVALIDARG;
    const char *value = input;
    if (method == 20u || ((method == 9u || method == 17u) && input[0])) {
        if (!win_link_path(process, input, path, host)) return WIN_LINK_E_INVALIDARG;
        value = path;
    }
    memcpy(destination, value, strlen(value) + 1u);
    if (method == 17u) link->icon_index = (uint32_t)args[2];
    link->dirty = 1u;
    return 0u;
}

static uint32_t win_link_method(xxemul_windows *process, win_shell_link **slot, int persist, unsigned method, const uint64_t *args)
{
    win_shell_link *link = *slot;
    uint8_t width = win_word_size(process->emulator);
    if (method == 0u) {
        uint8_t iid[16];
        if (!args[2] || !win_store(process, args[2], width, 0u) ||
            !args[1] || !win_read(process, args[1], iid, sizeof(iid))) return WIN_LINK_E_POINTER;
        return win_link_publish(process, link, win_link_interface(iid), args[2]);
    }
    if (method == 1u) return link->references < UINT32_MAX ? ++link->references : UINT32_MAX;
    if (method == 2u) {
        uint32_t remaining = --link->references;
        if (!remaining) win_link_drop(process, slot);
        return remaining;
    }
    if (!persist) return win_link_primary_call(process, link, method, args);
    switch (method) {
        case 3u: return args[1] && win_write(process, args[1], win_link_clsid, sizeof(win_link_clsid)) ? 0u : WIN_LINK_E_POINTER;
        case 4u: return !link->dirty; /* S_OK when dirty, S_FALSE otherwise. */
        case 6u: return win_link_save(process, link, args[1], args[2] != 0u);
        default: return WIN_LINK_E_NOTIMPL;
    }
}

static int win_shell_link_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    uint64_t first = process->runtime_base + WIN_LINK_THUNKS;
    size_t methods = sizeof(win_link_abi) + sizeof(win_link_persist_abi);
    if (ip < first || ip - first >= methods * WIN_THUNK_STRIDE || (ip - first) % WIN_THUNK_STRIDE) return 0;
    size_t index = (size_t)((ip - first) / WIN_THUNK_STRIDE);
    int persist = index >= sizeof(win_link_abi);
    unsigned method = (unsigned)(persist ? index - sizeof(win_link_abi) : index);
    uint8_t width = win_word_size(process->emulator), count = persist ? win_link_persist_abi[method] : win_link_abi[method];
    uint64_t args[5], return_address;
    xxemul_x86_state *cpu = &process->emulator->x86;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, cpu->gpr[XXEMUL_X86_RSP], width, &return_address)) return 1;
    for (uint8_t i = 0u; i < count; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    win_shell_link **slot = &process->shell_links;
    while (*slot && (persist ? (*slot)->address + width != args[0] :
           (*slot)->address != args[0] && (*slot)->address + 2u * width != args[0])) slot = &(*slot)->next;
    if (!*slot) return 1;
    cpu->gpr[XXEMUL_X86_RAX] = win_link_method(process, slot, persist, method, args);
    cpu->ip = return_address;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u * (count + 1u);
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = return_address;
        info->size = 1u;
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}
