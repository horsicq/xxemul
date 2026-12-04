/* Legacy shell folders use process-local PIDLs and paths in the guest volume. */
static const struct {
    uint16_t csidl;
    const char *path;
} win_shell_folders[] = {
    {0x02u, "C:\\Users\\Default\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs"},
    {0x05u, "C:\\Users\\Default\\Documents"},
    {0x07u, "C:\\Users\\Default\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup"},
    {0x09u, "C:\\Users\\Default\\AppData\\Roaming\\Microsoft\\Windows\\SendTo"},
    {0x0bu, "C:\\Users\\Default\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu"},
    {0x10u, "C:\\Users\\Default\\Desktop"},
    {0x14u, "C:\\Windows\\Fonts"},
    {0x16u, "C:\\ProgramData\\Microsoft\\Windows\\Start Menu"},
    {0x17u, "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs"},
    {0x18u, "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\Startup"},
    {0x19u, "C:\\Users\\Public\\Desktop"},
    {0x1au, "C:\\Users\\Default\\AppData\\Roaming"},
    {0x1cu, "C:\\Users\\Default\\AppData\\Local"},
    {0x23u, "C:\\ProgramData"},
};

#define WIN_SHELL_PIDLS_OFFSET (WIN_SHELL_MALLOC_OFFSET + 0x50u)
#define WIN_SHELL_MALLOC_THUNKS (WIN_SHELL_MALLOC_OFFSET + 0xd0u)
#define WIN_SHELL_FOLDER_COUNT (sizeof(win_shell_folders) / sizeof(win_shell_folders[0]))

_Static_assert(WIN_SHELL_PIDLS_OFFSET + WIN_SHELL_FOLDER_COUNT * 8u <= WIN_SHELL_MALLOC_THUNKS,
               "Shell PIDL slots must fit between the allocator vtable and thunks");
_Static_assert(WIN_SHELL_MALLOC_THUNKS + 4u * 8u <= WIN_RPC_PROXY_VTABLE_OFFSET,
               "Shell allocator thunks must fit before the RPC proxy factory");

static uint64_t win_shell_folder_pidl(const xxemul_windows *process, size_t index)
{
    return process->runtime_base + WIN_SHELL_PIDLS_OFFSET + index * 8u;
}

static xxemul_status win_shell_malloc_call(xxemul_windows *process, uint64_t output, uint64_t *result)
{
    static const uint8_t method_thunks[] = {3u, 0u, 0u, 1u, 2u, 1u, 1u, 1u, 0u};
    static const uint8_t stack_bytes[] = {4u, 8u, 12u, 12u};
    static const uint32_t return_values[] = {1u, 0u, 0u, 0x80004002u};
    uint64_t object = process->runtime_base + WIN_SHELL_MALLOC_OFFSET;
    uint64_t vtable = object + 8u, thunks = process->runtime_base + WIN_SHELL_MALLOC_THUNKS;
    unsigned width = win_word_size(process->emulator);
    size_t i;

    *result = 0x80004003u; /* E_POINTER */
    if (!output || !win_memory_span(process, output, width)) return XXEMUL_STATUS_OK;
    if (process->emulator->arch != XXEMUL_ARCH_X86) {
        if (!win_store(process, output, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 0x80004001u; /* E_NOTIMPL */
        return XXEMUL_STATUS_OK;
    }

    /* The Shell's fixed PIDL slots live for the process lifetime. Free(this, pidl)
     * leaves that storage intact. Other methods keep their own ABI even when unused. */
    for (i = 0u; i < sizeof(stack_bytes); ++i) {
        uint8_t code[] = {0xb8u, 0u, 0u, 0u, 0u, 0xc2u, stack_bytes[i], 0u}; /* mov eax, value; ret n */
        win_put32(code + 1u, return_values[i]);
        if (width == 8u) code[5] = 0xc3u; /* ret */
        if (!win_write(process, thunks + i * sizeof(code), code, sizeof(code))) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    for (i = 0u; i < sizeof(method_thunks); ++i) {
        if (!win_store(process, vtable + i * width, width, thunks + method_thunks[i] * 8u))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!win_store(process, object, width, vtable) || !win_store(process, output, width, object))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 0u; /* S_OK */
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_shell_folders_call(xxemul_windows *process, const char *name,
                                           const uint64_t *arg, uint64_t *result)
{
    size_t i;
    if (strcmp(name, "SHGetMalloc") == 0) return win_shell_malloc_call(process, arg[0], result);
    if (strcmp(name, "SHGetSpecialFolderLocation") == 0) {
        unsigned width = win_word_size(process->emulator);
        uint64_t pidl = 0u;
        uint32_t csidl = (uint32_t)arg[1];
        *result = 0x80004003u; /* E_POINTER */
        if (!arg[2] || !win_memory_span(process, arg[2], width)) return XXEMUL_STATUS_OK;
        for (i = 0u; i < WIN_SHELL_FOLDER_COUNT; ++i) {
            if (win_shell_folders[i].csidl == csidl) {
                uint8_t item[8] = {6u, 0u, 'X', 'X', (uint8_t)csidl, 0u, 0u, 0u};
                pidl = win_shell_folder_pidl(process, i);
                if (!win_write(process, pidl, item, sizeof(item))) return XXEMUL_STATUS_ADDRESS_FAULT;
                break;
            }
        }
        if (!win_store(process, arg[2], width, pidl)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = pidl ? 0u : 0x80070057u; /* S_OK / E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }

    if (win_equal(name, "SHGetFolderPathA") || win_equal(name, "SHGetFolderPathW")) {
        const char *path = "";
        int wide = win_suffix(name, "W");
        unsigned width = wide ? 2u : 1u;
        uint32_t csidl = (uint32_t)arg[1] & ~UINT32_C(0x4000); /* CSIDL_FLAG_DONT_VERIFY */
        size_t length;
        if (arg[3] <= 1u) { /* Current and default folders share the same guest paths. */
            for (i = 0u; i < WIN_SHELL_FOLDER_COUNT; ++i) {
                if (win_shell_folders[i].csidl == csidl) {
                    path = win_shell_folders[i].path;
                    break;
                }
            }
        }
        length = strlen(path) + 1u;
        *result = 0x80004003u; /* E_POINTER */
        if (!arg[4] || !win_memory_span(process, arg[4], length * width)) return XXEMUL_STATUS_OK;
        if (wide ? !win_write_wide(process, arg[4], path, length) : !win_write(process, arg[4], path, length))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = *path ? 0u : 0x80070057u; /* S_OK / E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }

    /* The unsuffixed Shell32 export uses the ANSI buffer. */
    {
        int wide = win_suffix(name, "W");
        unsigned width = wide ? 2u : 1u;
        *result = 0u;
        if (!arg[1] || !win_memory_span(process, arg[1], width)) return XXEMUL_STATUS_OK;
        for (i = 0u; i < WIN_SHELL_FOLDER_COUNT; ++i) {
            uint64_t pidl = win_shell_folder_pidl(process, i), item;
            if (arg[0] == pidl && win_load(process, pidl, 8u, &item) &&
                item == (UINT64_C(0x58580006) | ((uint64_t)win_shell_folders[i].csidl << 32u))) {
                const char *path = win_shell_folders[i].path;
                size_t length = strlen(path) + 1u;
                if (!win_memory_span(process, arg[1], length * width)) return XXEMUL_STATUS_OK;
                if (wide ? !win_write_wide(process, arg[1], path, length) : !win_write(process, arg[1], path, length))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                *result = 1u;
                return XXEMUL_STATUS_OK;
            }
        }
        return win_store(process, arg[1], width, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
}

