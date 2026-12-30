typedef enum win_msvcp_sync_op {
    WIN_MSVC_THRD_ID,
    WIN_MSVC_THRD_JOIN,
    WIN_MSVC_THRD_DETACH,
    WIN_MSVC_THRD_YIELD,
    WIN_MSVC_MTX_INIT,
    WIN_MSVC_MTX_LOCK,
    WIN_MSVC_MTX_TRYLOCK,
    WIN_MSVC_MTX_UNLOCK,
    WIN_MSVC_MTX_OWNS,
    WIN_MSVC_CND_INIT,
    WIN_MSVC_CND_WAIT,
    WIN_MSVC_CND_SIGNAL,
    WIN_MSVC_CND_BROADCAST,
    WIN_MSVC_CND_REGISTER_EXIT,
    WIN_MSVC_CND_UNREGISTER_EXIT,
    WIN_MSVC_CND_EXIT_BROADCAST,
    WIN_MSVC_PERF_FREQUENCY,
    WIN_MSVC_PERF_COUNTER
} win_msvcp_sync_op;

typedef struct win_msvcp_sync_export {
    const char *name;
    win_msvcp_sync_op operation;
    uint8_t words32, words64;
} win_msvcp_sync_export;

static const win_msvcp_sync_export win_msvcp_sync_exports[] = {
    {"_Thrd_id", WIN_MSVC_THRD_ID, 0u, 0u},
    {"_Thrd_join", WIN_MSVC_THRD_JOIN, 3u, 2u},
    {"_Thrd_detach", WIN_MSVC_THRD_DETACH, 2u, 1u},
    {"_Thrd_yield", WIN_MSVC_THRD_YIELD, 0u, 0u},
    {"_Mtx_init_in_situ", WIN_MSVC_MTX_INIT, 2u, 2u},
    {"_Mtx_lock", WIN_MSVC_MTX_LOCK, 1u, 1u},
    {"_Mtx_trylock", WIN_MSVC_MTX_TRYLOCK, 1u, 1u},
    {"_Mtx_unlock", WIN_MSVC_MTX_UNLOCK, 1u, 1u},
    {"_Mtx_current_owns", WIN_MSVC_MTX_OWNS, 1u, 1u},
    {"_Cnd_init_in_situ", WIN_MSVC_CND_INIT, 1u, 1u},
    {"_Cnd_wait", WIN_MSVC_CND_WAIT, 2u, 2u},
    {"_Cnd_signal", WIN_MSVC_CND_SIGNAL, 1u, 1u},
    {"_Cnd_broadcast", WIN_MSVC_CND_BROADCAST, 1u, 1u},
    {"_Cnd_register_at_thread_exit", WIN_MSVC_CND_REGISTER_EXIT, 3u, 3u},
    {"_Cnd_unregister_at_thread_exit", WIN_MSVC_CND_UNREGISTER_EXIT, 1u, 1u},
    {"_Cnd_do_broadcast_at_thread_exit", WIN_MSVC_CND_EXIT_BROADCAST, 0u, 0u},
    {"_Query_perf_frequency", WIN_MSVC_PERF_FREQUENCY, 0u, 0u},
    {"_Query_perf_counter", WIN_MSVC_PERF_COUNTER, 0u, 0u}
};

static int win_msvcp_sync_module(const char *module)
{
    return win_equal(module, "msvcp140.dll") || win_equal(module, "msvcp140d.dll");
}

static const win_msvcp_sync_export *win_msvcp_sync_export_of(const char *module, const char *name)
{
    if (win_msvcp_sync_module(module))
        for (size_t i = 0u; i < sizeof(win_msvcp_sync_exports) / sizeof(*win_msvcp_sync_exports); ++i)
            if (!strcmp(name, win_msvcp_sync_exports[i].name)) return &win_msvcp_sync_exports[i];
    return NULL;
}

typedef enum win_syncstream_op {
    WIN_SYNCSTREAM_NONE,
    WIN_SYNCSTREAM_ACQUIRE,
    WIN_SYNCSTREAM_RELEASE
} win_syncstream_op;

static const char win_syncstream_acquire_name[] = "__std_acquire_shared_mutex_for_instance";
static const char win_syncstream_release_name[] = "__std_release_shared_mutex_for_instance";

static int win_msvcp_atomic_wait_module(const char *module)
{
    return win_equal(module, "msvcp140_atomic_wait.dll") || win_equal(module, "msvcp140d_atomic_wait.dll");
}

static win_syncstream_op win_syncstream_export_of(const win_api *api)
{
    if (api->name[0] != '_' || api->name[1] != '_' || !win_msvcp_atomic_wait_module(api->module)) return WIN_SYNCSTREAM_NONE;
    if (!strcmp(api->name, win_syncstream_acquire_name)) return WIN_SYNCSTREAM_ACQUIRE;
    if (!strcmp(api->name, win_syncstream_release_name)) return WIN_SYNCSTREAM_RELEASE;
    return WIN_SYNCSTREAM_NONE;
}
