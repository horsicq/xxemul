/* SPDX-License-Identifier: MIT */

static void win_com_reset_if_idle(xxemul_windows *process)
{
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i)
        if (process->threads[i].active && process->threads[i].com_references) return;
    for (size_t i = 0u; i < process->com_class_count; ++i) {
        win_com_class *entry = &process->com_classes[i];
        if (entry->cookie) (void)win_rpc_proxy_ref(process, entry->factory, 0, NULL);
    }
    process->com_class_count = 0u;
    process->com_proxy_count = 0u;
}

static uint32_t win_com_proxy_id_call(xxemul_windows *process, const uint64_t *args, int registering)
{
    uint8_t iid[16], clsid[16] = {0};
    size_t i;
    if (!win_memory_span(process, args[0], sizeof(iid)) || !win_memory_span(process, args[1], sizeof(clsid)) ||
        !win_read(process, args[0], iid, sizeof(iid))) return 0x80070057u; /* E_INVALIDARG */
    for (i = 0u; i < process->com_proxy_count; ++i)
        if (!memcmp(process->com_proxy_ids[i].iid, iid, sizeof(iid))) break;
    if (!registering) {
        if (i < process->com_proxy_count) memcpy(clsid, process->com_proxy_ids[i].clsid, sizeof(clsid));
        if (!win_write(process, args[1], clsid, sizeof(clsid))) return 0x80070057u;
        return i < process->com_proxy_count ? 0u : 0x80040155u; /* REGDB_E_IIDNOTREG */
    }
    if (!win_read(process, args[1], clsid, sizeof(clsid))) return 0x80070057u;
    if (i == process->com_proxy_count) {
        if (i == process->com_proxy_capacity) {
            size_t capacity = process->com_proxy_capacity;
            if (capacity > SIZE_MAX / 2u / sizeof(win_com_proxy_id)) return 0x8007000eu;
            capacity = capacity ? capacity * 2u : 16u;
            win_com_proxy_id *ids = realloc(process->com_proxy_ids, capacity * sizeof(*ids));
            if (!ids) return 0x8007000eu;
            process->com_proxy_ids = ids;
            process->com_proxy_capacity = capacity;
        }
        memcpy(process->com_proxy_ids[i].iid, iid, sizeof(iid));
        ++process->com_proxy_count;
    }
    memcpy(process->com_proxy_ids[i].clsid, clsid, sizeof(clsid));
    return 0u;
}

static uint32_t win_com_register_class(xxemul_windows *process, const uint64_t *args)
{
    uint8_t clsid[16];
    size_t i;
    if (!win_memory_span(process, args[0], sizeof(clsid)) || !win_memory_span(process, args[4], 4u) ||
        !win_read(process, args[0], clsid, sizeof(clsid)) || !win_store(process, args[4], 4u, 0u)) return 0x80070057u;
    if (args[2] != 1u || (args[3] != 1u && args[3] != 2u)) return 0x80004001u; /* E_NOTIMPL */
    for (i = 0u; i < process->com_class_count; ++i)
        if (!process->com_classes[i].cookie) break;
    if (process->com_class_cookie == UINT32_MAX) return 0x8007000eu;
    if (i == process->com_class_capacity) {
        size_t capacity = process->com_class_capacity;
        if (capacity > SIZE_MAX / 2u / sizeof(win_com_class)) return 0x8007000eu;
        capacity = capacity ? capacity * 2u : 16u;
        win_com_class *classes = realloc(process->com_classes, capacity * sizeof(*classes));
        if (!classes) return 0x8007000eu;
        process->com_classes = classes;
        process->com_class_capacity = capacity;
    }
    if (!win_rpc_proxy_ref(process, args[1], 1, NULL)) return 0x80004001u;
    uint32_t cookie = process->com_class_cookie + 1u;
    if (!win_store(process, args[4], 4u, cookie)) {
        (void)win_rpc_proxy_ref(process, args[1], 0, NULL);
        return 0x80070057u;
    }
    win_com_class *entry = &process->com_classes[i];
    memcpy(entry->clsid, clsid, sizeof(clsid));
    entry->factory = args[1];
    entry->cookie = cookie;
    if (i == process->com_class_count) ++process->com_class_count;
    process->com_class_cookie = cookie;
    return 0u;
}

static uint32_t win_com_revoke_class(xxemul_windows *process, uint32_t cookie)
{
    if (cookie) {
        for (size_t i = 0u; i < process->com_class_count; ++i) {
            win_com_class *entry = &process->com_classes[i];
            if (entry->cookie != cookie) continue;
            (void)win_rpc_proxy_ref(process, entry->factory, 0, NULL);
            entry->cookie = 0u;
            return 0u;
        }
    }
    return 0x800401fbu; /* CO_E_OBJNOTREG */
}

static uint32_t win_com_get_class(xxemul_windows *process, const uint64_t *args)
{
    uint8_t clsid[16], iid[16];
    uint8_t width = win_word_size(process->emulator);
    if (!win_memory_span(process, args[4], width) || !win_store(process, args[4], width, 0u)) return 0x80004003u; /* E_POINTER */
    if (!win_memory_span(process, args[0], sizeof(clsid)) || !win_memory_span(process, args[3], sizeof(iid)) ||
        !win_read(process, args[0], clsid, sizeof(clsid)) || !win_read(process, args[3], iid, sizeof(iid))) return 0x80070057u;
    if (!(args[1] & 1u) || args[2]) return 0x80040154u; /* REGDB_E_CLASSNOTREG */
    for (size_t i = 0u; i < process->com_class_count; ++i) {
        const win_com_class *entry = &process->com_classes[i];
        uint64_t object = 0u;
        if (!entry->cookie || memcmp(entry->clsid, clsid, sizeof(clsid))) continue;
        uint32_t hr = win_rpc_proxy_query(process, entry->factory, iid, &object);
        if (hr) return hr;
        if (win_store(process, args[4], width, object)) return 0u;
        (void)win_rpc_proxy_ref(process, object, 0, NULL);
        return 0x80004003u;
    }
    return 0x80040154u;
}

static int win_com_registration(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result)
{
    int register_proxy = win_equal(name, "CoRegisterPSClsid"), get_proxy = win_equal(name, "CoGetPSClsid");
    int register_class = win_equal(name, "CoRegisterClassObject"), get_class = win_equal(name, "CoGetClassObject");
    int revoke_class = win_equal(name, "CoRevokeClassObject");
    if (!register_proxy && !get_proxy && !register_class && !get_class && !revoke_class) return 0;
    if (!process->threads[process->thread_current].com_references) *result = 0x800401f0u; /* CO_E_NOTINITIALIZED */
    else if (register_proxy || get_proxy) *result = win_com_proxy_id_call(process, args, register_proxy);
    else if (register_class) *result = win_com_register_class(process, args);
    else if (get_class) *result = win_com_get_class(process, args);
    else *result = win_com_revoke_class(process, (uint32_t)args[0]);
    return 1;
}
