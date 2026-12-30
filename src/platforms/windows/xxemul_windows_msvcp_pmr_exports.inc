enum win_pmr_operation {
    WIN_PMR_NULL, WIN_PMR_NEW_ALIGNED, WIN_PMR_NEW_UNALIGNED,
    WIN_PMR_GET_ALIGNED, WIN_PMR_GET_UNALIGNED, WIN_PMR_SET_ALIGNED, WIN_PMR_SET_UNALIGNED,
    WIN_PMR_DESTROY, WIN_PMR_ALLOCATE, WIN_PMR_NULL_ALLOCATE,
    WIN_PMR_DEALLOCATE, WIN_PMR_NULL_DEALLOCATE, WIN_PMR_EQUAL
};

typedef struct win_pmr_export {
    const char *name;
    enum win_pmr_operation operation;
    uint8_t words, member;
} win_pmr_export;

static const win_pmr_export win_pmr_exports[] = {
    {"null_memory_resource", WIN_PMR_NULL, 0u, 0u},
    {"_Aligned_new_delete_resource", WIN_PMR_NEW_ALIGNED, 0u, 0u},
    {"_Unaligned_new_delete_resource", WIN_PMR_NEW_UNALIGNED, 0u, 0u},
    {"_Aligned_get_default_resource", WIN_PMR_GET_ALIGNED, 0u, 0u},
    {"_Unaligned_get_default_resource", WIN_PMR_GET_UNALIGNED, 0u, 0u},
    {"_Aligned_set_default_resource", WIN_PMR_SET_ALIGNED, 1u, 0u},
    {"_Unaligned_set_default_resource", WIN_PMR_SET_UNALIGNED, 1u, 0u},
    {"__xxemul_pmr_destroy", WIN_PMR_DESTROY, 1u, 1u},
    {"__xxemul_pmr_allocate", WIN_PMR_ALLOCATE, 2u, 1u},
    {"__xxemul_pmr_null_allocate", WIN_PMR_NULL_ALLOCATE, 2u, 1u},
    {"__xxemul_pmr_deallocate", WIN_PMR_DEALLOCATE, 3u, 1u},
    {"__xxemul_pmr_null_deallocate", WIN_PMR_NULL_DEALLOCATE, 3u, 1u},
    {"__xxemul_pmr_equal", WIN_PMR_EQUAL, 1u, 1u}
};

static int win_pmr_module(const char *module)
{
    return win_equal(module, "msvcp140_1.dll") || win_equal(module, "msvcp140_1d.dll");
}

static const win_pmr_export *win_pmr_export_of(const win_api *api)
{
    if (api->cpp_ready) return (const win_pmr_export *)api->cpp_pmr;
    if (!win_pmr_module(api->module)) return NULL;
    for (size_t i = 0u; i < sizeof(win_pmr_exports) / sizeof(*win_pmr_exports); ++i) {
        if (!strcmp(api->name, win_pmr_exports[i].name)) return &win_pmr_exports[i];
    }
    return NULL;
}
