static xxemul_status win_crt_get_buffer_pointers(xxemul_windows *process, const char *module,
                                                const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    if (win_crt_stream_fd(process, arg[0]) == WIN_MAX_CRT_FDS) {
        *result = 22u;
        return win_crt_invalid_errno(process, module, 22u);
    }

    /* UCRT exposes the addresses of its base, current pointer and count
     * fields. filebuf stores those addresses as its get and put areas. */
    const uint64_t fields[] = {arg[0] + width, arg[0], arg[0] + 2u * width};
    for (unsigned i = 0u; i < sizeof(fields) / sizeof(*fields); ++i) {
        if (arg[i + 1u] && !win_store(process, arg[i + 1u], width, fields[i]))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_msvcp_fiopen(xxemul_windows *process, const uint64_t *arg, int wide,
                                     uint64_t *result)
{
    enum {
        in = 0x01u, out = 0x02u, ate = 0x04u, app = 0x08u, trunc = 0x10u, binary = 0x20u,
        nocreate = 0x40u, noreplace = 0x80u
    };
    const unsigned mode = (uint32_t)arg[1];
    const unsigned access_mode = (mode & (in | out | app | trunc)) | (mode & app ? out : 0u);
    char name[1024], crt_mode[5];
    const char *access;
    switch (access_mode) {
        case in: access = "r"; break;
        case out: case out | trunc: access = "w"; break;
        case out | app: access = "a"; break;
        case in | out: access = "r+"; break;
        case in | out | trunc: access = "w+"; break;
        case in | out | app: access = "a+"; break;
        default: return XXEMUL_STATUS_OK;
    }
    if ((mode & ~0xffu) || ((mode & noreplace) && (*access != 'w' || (mode & nocreate))))
        return XXEMUL_STATUS_OK;
    const win_path_read read = win_guest_path_text(process, arg[0], name, sizeof(name), wide);
    if (read == WIN_PATH_BAD_POINTER) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (read != WIN_PATH_OK || !name[0]) return win_crt_errno(process, 2u);
    if (mode & nocreate) {
        uint8_t attributes[36] = {0};
        if (win_query_file_attributes(process, name, attributes, 0)) return win_crt_errno(process, 2u);
    }
    size_t length = strlen(access);
    memcpy(crt_mode, access, length);
    if (mode & binary) crt_mode[length++] = 'b';
    if (mode & noreplace) crt_mode[length++] = 'x';
    crt_mode[length] = '\0';

    const uint64_t file = win_crt_fopen(process, name, crt_mode, (uint32_t)arg[2], WIN_MAX_CRT_FDS);
    if (!file) return win_crt_errno(process, win_crt_open_error(process->last_error));
    if (mode & ate) {
        const size_t fd = win_crt_stream_fd(process, file);
        xx_io_device *device = win_handle_io(process, win_crt_handle(process, fd));
        if (!device || xx_io_seek64(device, 0, SEEK_END) != 0) {
            (void)win_crt_close_fd(process, fd);
            return win_crt_errno(process, 22u);
        }
        win_crt_reposition(process, fd);
    }
    *result = file;
    return XXEMUL_STATUS_OK;
}
