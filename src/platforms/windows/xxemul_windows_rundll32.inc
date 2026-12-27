/* SPDX-License-Identifier: MIT */

static int win_rundll32_builtin_path(const xxemul_windows *process, const char *application)
{
    char normalized[128];
    const char *system = win_system_file(process, application);
    if (!win_copy(normalized, sizeof(normalized), application)) return 0;
    for (char *at = normalized; *at; ++at) if (*at == '/') *at = '\\';
    return win_equal(normalized, "rundll32") || win_equal(normalized, "rundll32.exe") ||
           (system && win_equal(system, "rundll32.exe")) ||
           win_equal(normalized, "C:\\Windows\\rundll32.exe");
}

static const char *win_rundll32_tail(const char *command)
{
    for (unsigned word = 0u; word < 2u; ++word) {
        while (*command == ' ' || *command == '\t') ++command;
        size_t backslashes = 0u;
        int quoted = 0;
        while (*command && (quoted || (*command != ' ' && *command != '\t'))) {
            if (*command == '\\') ++backslashes;
            else {
                if (*command == '"' && !(backslashes & 1u)) quoted = !quoted;
                backslashes = 0u;
            }
            ++command;
        }
    }
    while (*command == ' ' || *command == '\t') ++command;
    return command;
}

static void win_rundll32_section(uint8_t *section, const char *name, uint32_t rva, uint32_t raw,
                                 uint32_t size, uint32_t characteristics)
{
    memcpy(section, name, strlen(name));
    win_put32(section + 8u, size);
    win_put32(section + 12u, rva);
    win_put32(section + 16u, size);
    win_put32(section + 20u, raw);
    win_put32(section + 36u, characteristics);
}

static xxemul *win_rundll32_create_guest(const char *command, const char *item, uint16_t show, xxemul_status *status)
{
    enum { IMAGE_BASE = 0x400000, CODE = 0x1000, DATA = 0x2000, IMPORTS = 0x0,
           LOOKUP = 0x30, IAT = 0x48, NAMES = 0x60, DLL_NAME = 0xd0, ARGUMENTS = 0x100, LIBRARY = 0x900 };
    static const char *const functions[] = {"LoadLibraryA", "GetProcAddress", "GetModuleHandleA", "GetLastError", "ExitProcess"};
    enum { RUN_DLL_LOAD, RUN_DLL_PROC, RUN_DLL_HANDLE, RUN_DLL_ERROR, RUN_DLL_EXIT };
    const char *tail = win_rundll32_tail(command);
    size_t tail_size = strlen(tail) + 1u, item_size = item ? strlen(item) + 1u : 0u;
    const char *comma = item ? strrchr(item, ',') : NULL;
    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!comma || comma == item || !comma[1] || tail_size > LIBRARY - ARGUMENTS || item_size > 0x1000u - LIBRARY) return NULL;
    uint32_t procedure = IMAGE_BASE + DATA + LIBRARY + (uint32_t)(comma - item) + 1u;
    if (comma[1] == '#') {
        char *end;
        unsigned long ordinal = strtoul(comma + 2u, &end, 10);
        if (!ordinal || *end || ordinal > UINT16_MAX) return NULL;
        procedure = (uint32_t)ordinal;
    }
    uint8_t image[0x1400] = {0}, *pe = image + 0x80u, *optional = pe + 24u;
    uint8_t *section = optional + 224u, *text = image + 0x200u, *data = image + 0x400u;
    memcpy(image, "MZ", 2u);
    win_put32(image + 0x3cu, 0x80u);
    memcpy(pe, "PE\0\0", 4u);
    win_put16(pe + 4u, 0x14cu);
    win_put16(pe + 6u, 2u);
    win_put16(pe + 20u, 224u);
    win_put16(pe + 22u, 0x103u);
    win_put16(optional, 0x10bu);
    win_put32(optional + 16u, CODE);
    win_put32(optional + 20u, CODE);
    win_put32(optional + 24u, DATA);
    win_put32(optional + 28u, IMAGE_BASE);
    win_put32(optional + 32u, 0x1000u);
    win_put32(optional + 36u, 0x200u);
    win_put16(optional + 40u, 5u);
    win_put16(optional + 48u, 5u);
    win_put32(optional + 56u, 0x3000u);
    win_put32(optional + 60u, 0x200u);
    win_put16(optional + 68u, 2u);
    win_put32(optional + 72u, 0x100000u);
    win_put32(optional + 76u, 0x1000u);
    win_put32(optional + 80u, 0x100000u);
    win_put32(optional + 84u, 0x1000u);
    win_put32(optional + 92u, 16u);
    win_put32(optional + 104u, DATA + IMPORTS);
    win_put32(optional + 108u, 40u);
    win_rundll32_section(section, ".text", CODE, 0x200u, 0x200u, 0x60000020u);
    win_rundll32_section(section + 40u, ".data", DATA, 0x400u, 0x1000u, 0xc0000040u);

    win_put32(data + IMPORTS, DATA + LOOKUP);
    win_put32(data + IMPORTS + 12u, DATA + DLL_NAME);
    win_put32(data + IMPORTS + 16u, DATA + IAT);
    memcpy(data + DLL_NAME, "kernel32.dll", sizeof("kernel32.dll"));
    size_t cursor = NAMES;
    for (size_t i = 0u; i < sizeof(functions) / sizeof(*functions); ++i) {
        size_t length = strlen(functions[i]) + 1u;
        win_put32(data + LOOKUP + i * 4u, DATA + (uint32_t)cursor);
        win_put32(data + IAT + i * 4u, DATA + (uint32_t)cursor);
        memcpy(data + cursor + 2u, functions[i], length);
        cursor = (cursor + 2u + length + 1u) & ~(size_t)1u;
    }
    memcpy(data + ARGUMENTS, tail, tail_size);
    memcpy(data + LIBRARY, item, item_size);
    data[LIBRARY + (size_t)(comma - item)] = 0u;

    /* PE32 stdcall entry. Its IAT is bound by the normal guest loader, so
     * LoadLibrary and the RunDLL export execute in this independent guest. */
    static const uint8_t instructions[] = {
        0x68, 0,0,0,0, 0xff,0x15, 0,0,0,0,             /* LoadLibraryA(library) */
        0x85,0xc0, 0x74,0,                            /* on error, exit with GetLastError */
        0x68, 0,0,0,0, 0x50, 0xff,0x15, 0,0,0,0,      /* GetProcAddress(module, procedure) */
        0x85,0xc0, 0x74,0,
        0x89,0xc6,                                    /* keep the export in ESI across kernel32 calls */
        0x6a,0, 0xff,0x15, 0,0,0,0,                  /* GetModuleHandleA(NULL) */
        0x68, 0,0,0,0, 0x68, 0,0,0,0, 0x50, 0x6a,0,  /* show, tail, instance, HWND */
        0xff,0xd6,                                    /* call the guest export */
        0x6a,0, 0xff,0x15, 0,0,0,0,                  /* ExitProcess(0) */
        0xff,0x15, 0,0,0,0, 0x50,                    /* GetLastError(), push EAX */
        0xff,0x15, 0,0,0,0                           /* ExitProcess(last_error) */
    };
    memcpy(text, instructions, sizeof(instructions));
    win_put32(text + 1u, IMAGE_BASE + DATA + LIBRARY);
    win_put32(text + 7u, IMAGE_BASE + DATA + IAT + 4u * RUN_DLL_LOAD);
    text[14] = 64u - 15u;
    win_put32(text + 16u, procedure);
    win_put32(text + 23u, IMAGE_BASE + DATA + IAT + 4u * RUN_DLL_PROC);
    text[30] = 64u - 31u;
    win_put32(text + 37u, IMAGE_BASE + DATA + IAT + 4u * RUN_DLL_HANDLE);
    win_put32(text + 42u, show);
    win_put32(text + 47u, IMAGE_BASE + DATA + ARGUMENTS);
    win_put32(text + 60u, IMAGE_BASE + DATA + IAT + 4u * RUN_DLL_EXIT);
    win_put32(text + 66u, IMAGE_BASE + DATA + IAT + 4u * RUN_DLL_ERROR);
    win_put32(text + 73u, IMAGE_BASE + DATA + IAT + 4u * RUN_DLL_EXIT);
    return xxemul_create_image(XXEMUL_IMAGE_PE32, image, sizeof(image), status);
}
