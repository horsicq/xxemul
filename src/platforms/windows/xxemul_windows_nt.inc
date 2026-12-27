/* Native NT object/process helpers. The backing objects are the same canonical
 * files, mappings and memory records used by the Win32 APIs. */
static uint32_t win_nt_status(uint32_t error)
{
    switch (error) {
        case 2u: case 3u: case 126u: return UINT32_C(0xc000003a); /* OBJECT_NAME_NOT_FOUND */
        case 4u: return UINT32_C(0xc0000008); /* STATUS_INVALID_HANDLE */
        case 5u: return UINT32_C(0xc0000022); /* STATUS_ACCESS_DENIED */
        case 6u: return UINT32_C(0xc0000008);
        case 8u: return UINT32_C(0xc0000017); /* STATUS_NO_MEMORY */
        case 32u: return UINT32_C(0xc0000043); /* STATUS_SHARING_VIOLATION */
        case 50u: return UINT32_C(0xc00000bb); /* STATUS_NOT_SUPPORTED */
        case 87u: return UINT32_C(0xc000000d); /* STATUS_INVALID_PARAMETER */
        case 183u: return UINT32_C(0xc0000035); /* STATUS_OBJECT_NAME_COLLISION */
        case 998u: return UINT32_C(0xc0000005); /* STATUS_ACCESS_VIOLATION */
        default: return UINT32_C(0xc0000001); /* STATUS_UNSUCCESSFUL */
    }
}

static uint32_t win_nt_store_io_status(xxemul_windows *process, uint64_t address, uint32_t status, uint64_t information)
{
    uint8_t width = win_word_size(process->emulator);
    if (!address) return status;
    if (!win_memory_span(process, address, 2u * width) || !win_store(process, address, width, status) ||
        !win_store(process, address + width, width, information)) return UINT32_C(0xc0000005);
    return status;
}

static uint32_t win_nt_object_name(xxemul_windows *process, uint64_t attributes, char *output, size_t capacity)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t length, root, descriptor, value;
    xxemul_windows_unicode_value unicode;
    size_t index, used = 0, start = 0;
    if (!attributes || !win_load(process, attributes, 4u, &length) || length != (width == 8u ? 48u : 24u) ||
        !win_load(process, attributes + width, width, &root) || root != 0u ||
        !win_load(process, attributes + 2u * width, width, &descriptor) || !descriptor ||
        !win_process_unicode(process, descriptor, &unicode) || !unicode.address || !unicode.length || (unicode.length & 1u))
        return UINT32_C(0xc000000d);
    if (unicode.length >= 8u) {
        uint64_t c0, c1, c2, c3;
        if (!win_load(process, unicode.address, 2u, &c0) || !win_load(process, unicode.address + 2u, 2u, &c1) ||
            !win_load(process, unicode.address + 4u, 2u, &c2) || !win_load(process, unicode.address + 6u, 2u, &c3))
            return UINT32_C(0xc0000005);
        if (c0 == '\\' && c1 == '?' && c2 == '?' && c3 == '\\') start = 4u;
    }
    for (index = start; index < unicode.length / 2u; ++index) {
        if (!win_load(process, unicode.address + index * 2u, 2u, &value)) return UINT32_C(0xc0000005);
        if (!value || value > 0x7fu) return UINT32_C(0xc000000d);
        if (used + 1u >= capacity) return UINT32_C(0xc000000d);
        output[used++] = (char)value;
    }
    if (!used) return UINT32_C(0xc000000d);
    output[used] = 0;
    return 0u;
}

static uint32_t win_nt_mapped_path(xxemul_windows *process, uint64_t address, char *output, size_t capacity)
{
    size_t index;
    const char *path = NULL;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        const win_handle *mapping = &process->handles[index];
        if (mapping->kind != WIN_HANDLE_MAPPING || !mapping->view_address || address < mapping->view_address ||
            address - mapping->view_address >= mapping->view_size) continue;
        path = mapping->file_path;
        break;
    }
    if (!path) {
        uint64_t base = 0u;
        if (win_image_owner_base(process, address, &base) != XXEMUL_STATUS_OK || !base) return UINT32_C(0xc000000d);
        if (base == process->image_base) path = process->guest_program_path;
        else {
            const char *module = win_module_name(process, base);
            if (!module) return UINT32_C(0xc000000d);
            if (snprintf(output, capacity, "%s\\%s", win_system_directory(process), module) >= (int)capacity) return UINT32_C(0xc000000d);
            path = output;
        }
    }
    if (!path || !*path) return UINT32_C(0xc000000d);
    {
        const char *display = path;
        /* Report a DOS path, not the NT object-manager prefix. */
        if (!strncmp(display, "\\??\\", 4u)) display += 4u;
        else if (!strncmp(display, "\\DosDevices\\", 12u)) display += 12u;
        if (path != output || display != path) {
            if (snprintf(output, capacity, "%s", display) >= (int)capacity) return UINT32_C(0xc000000d);
        }
    }
    return 0u;
}

static uint32_t win_nt_map_view_access(uint32_t protect)
{
    switch (protect) {
        case 2u: return 1u; /* PAGE_READONLY -> FILE_MAP_READ */
        case 4u: return 3u; /* PAGE_READWRITE -> FILE_MAP_READ | FILE_MAP_WRITE */
        case 8u: return 4u; /* PAGE_WRITECOPY -> FILE_MAP_COPY */
        case 0x20u: return 0x20u; /* PAGE_EXECUTE -> FILE_MAP_EXECUTE */
        case 0x40u: return 0x21u; /* PAGE_EXECUTE_READ -> FILE_MAP_EXECUTE | FILE_MAP_READ */
        case 0x80u: return 0x23u; /* PAGE_EXECUTE_READWRITE */
        default: return 0u;
    }
}
