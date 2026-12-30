/* SPDX-License-Identifier: MIT */

#define WIN_GDIPLUS_ALLOCATION_OWNER (UINT64_MAX - 1u)
#define WIN_GDIPLUS_TOKEN_OWNER (UINT64_MAX - 2u)

static xxemul_status win_gdiplus_startup(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t version, callback, suppress_thread;
    if (!args[0] || !args[1]) {
        *result = 2u; /* InvalidParameter */
        return XXEMUL_STATUS_OK;
    }
    if (!win_memory_span(process, args[1], 2u * width + 8u) ||
        !win_load(process, args[1], 4u, &version) || !win_load(process, args[1] + width, width, &callback) ||
        !win_load(process, args[1] + 2u * width, 4u, &suppress_thread)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (version != 1u && version != 2u) {
        *result = 17u; /* UnsupportedGdiplusVersion */
        return XXEMUL_STATUS_OK;
    }
    if (callback || suppress_thread) {
        *result = suppress_thread && !args[2] ? 2u : 6u; /* InvalidParameter or NotImplemented. */
        return XXEMUL_STATUS_OK;
    }
    uint64_t token = win_heap_alloc(process, width);
    if (!token) {
        *result = 3u; /* OutOfMemory */
        return XXEMUL_STATUS_OK;
    }
    win_allocation *entry = win_find_allocation(process, token);
    if (!win_store(process, args[0], width, token)) {
        win_allocation_release(process, entry);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    entry->heap_owner = WIN_GDIPLUS_TOKEN_OWNER;
    return XXEMUL_STATUS_OK;
}

static int win_gdiplus_api(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result, xxemul_status *status)
{
    *status = XXEMUL_STATUS_OK;
    if (win_equal(name, "GdipAlloc")) {
        *result = win_heap_alloc(process, args[0]);
        win_allocation *entry = win_find_allocation(process, *result);
        if (entry) entry->heap_owner = WIN_GDIPLUS_ALLOCATION_OWNER;
    } else if (win_equal(name, "GdiplusStartup")) {
        *status = win_gdiplus_startup(process, args, result);
    } else if (win_equal(name, "GdiplusShutdown")) {
        win_allocation *entry = win_find_allocation(process, args[0]);
        if (entry && entry->heap_owner == WIN_GDIPLUS_TOKEN_OWNER) win_allocation_release(process, entry);
    } else if (win_equal(name, "GdipFree")) {
        if (args[0]) {
            win_allocation *entry = win_find_allocation(process, args[0]);
            if (!entry || entry->heap_owner != WIN_GDIPLUS_ALLOCATION_OWNER) *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            else win_allocation_release(process, entry);
        }
    } else if (win_equal(name, "GdipCreateBitmapFromStream") || win_equal(name, "GdipCreateHBITMAPFromBitmap")) {
        *result = args[0] && args[1] ? 6u : 2u; /* NotImplemented or InvalidParameter. */
        if (args[1] && !win_store(process, args[1], win_word_size(process->emulator), 0u)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (win_equal(name, "GdipDisposeImage")) {
        *result = 2u; /* InvalidParameter: no modeled image handle. */
    } else return 0;
    return 1;
}
