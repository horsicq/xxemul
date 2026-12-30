/* Data and thunk identities live in the modeled module so they survive a
 * synthetic export table rebuild and use the ordinary guest memory format. */
#define WIN_MSVCP_DATA_RVA 0xc000u
#define WIN_MSVCP_DATA_SIZE 0x4000u

typedef struct win_msvcp_export {
    const char *x86, *x64;
    uint16_t operation;
    uint8_t words, member;
} win_msvcp_export;

typedef struct win_msvcp_data {
    const char *name;
    uint16_t offset;
} win_msvcp_data;

#include "xxemul_windows_msvcp_locale_exports.inc"
#include "xxemul_windows_msvcp_stream_exports.inc"
#include "xxemul_windows_msvcp_istream_exports.inc"

enum { WIN_MSVCP_LOCALE, WIN_MSVCP_STREAM, WIN_MSVCP_INPUT };

static int win_msvcp_module(const char *module)
{
    return win_equal(module, "msvcp140.dll") || win_equal(module, "msvcp140d.dll");
}

static const win_msvcp_export *win_msvcp_find(const win_api *api, int *stream)
{
    if (api->cpp_ready) {
        *stream = api->cpp_group;
        return (const win_msvcp_export *)api->cpp_export;
    }
    if (!win_msvcp_module(api->module)) return NULL;
    *stream = WIN_MSVCP_LOCALE;
    for (size_t i = 0u; i < sizeof(win_locale_exports) / sizeof(*win_locale_exports); ++i) {
        const win_msvcp_export *entry = &win_locale_exports[i];
        const char *name = api->abi_x86_32 ? entry->x86 : entry->x64;
        if (name && !strcmp(api->name, name)) return entry;
    }
    *stream = WIN_MSVCP_STREAM;
    for (size_t i = 0u; i < sizeof(win_stream_exports) / sizeof(*win_stream_exports); ++i) {
        const win_msvcp_export *entry = &win_stream_exports[i];
        const char *name = api->abi_x86_32 ? entry->x86 : entry->x64;
        if (name && !strcmp(api->name, name)) return entry;
    }
    *stream = WIN_MSVCP_INPUT;
    for (size_t i = 0u; i < sizeof(win_istream_exports) / sizeof(*win_istream_exports); ++i) {
        const win_msvcp_export *entry = &win_istream_exports[i];
        const char *name = api->abi_x86_32 ? entry->x86 : entry->x64;
        if (name && !strcmp(api->name, name)) return entry;
    }
    return NULL;
}

static const win_msvcp_data *win_msvcp_find_data(const char *name)
{
    for (size_t i = 0u; i < sizeof(win_locale_data) / sizeof(*win_locale_data); ++i)
        if (!strcmp(win_locale_data[i].name, name)) return &win_locale_data[i];
    for (size_t i = 0u; i < sizeof(win_stream_data) / sizeof(*win_stream_data); ++i)
        if (!strcmp(win_stream_data[i].name, name)) return &win_stream_data[i];
    return NULL;
}
