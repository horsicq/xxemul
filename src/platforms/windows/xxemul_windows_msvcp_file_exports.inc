/* The filebuf open helper takes ios_base::openmode and a CRT share mode. */
static const win_msvcp_export win_msvcp_file_exports[] = {
    {"?_Fiopen@std@@YAPAU_iobuf@@PBDHH@Z", "?_Fiopen@std@@YAPEAU_iobuf@@PEBDHH@Z", 0u, 3u, 0u},
    {"?_Fiopen@std@@YAPAU_iobuf@@PB_WHH@Z", "?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z", 1u, 3u, 0u}
};

static const win_msvcp_export *win_msvcp_file_export_of(const win_api *api)
{
    if (api->cpp_ready) return (const win_msvcp_export *)api->cpp_file;
    if (!win_msvcp_module(api->module)) return NULL;
    for (size_t i = 0u; i < sizeof(win_msvcp_file_exports) / sizeof(*win_msvcp_file_exports); ++i) {
        const win_msvcp_export *entry = &win_msvcp_file_exports[i];
        if (!strcmp(api->name, api->abi_x86_32 ? entry->x86 : entry->x64)) return entry;
    }
    return NULL;
}
