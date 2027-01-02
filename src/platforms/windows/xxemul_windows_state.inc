/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Transactional Windows process state. Included by xxemul_windows.c.
 *
 * The fixed process object is stored after all host pointers have been cleared.
 * Variable-length guest-owned objects follow in bounded sections. A load builds
 * a complete detached process and reopens and verifies every host file before
 * the generic state loader swaps it into the live process. Host callbacks,
 * debugger switches and frontend configuration are deliberately not serialized.
 */
#include "xxemul_state.h"
#include <xxfclib/algo/sha/xx_sha.h>

#define WIN_STATE_VERSION UINT32_C(1)
#define WIN_STATE_BLOB_LIMIT (UINT64_C(256) * 1024u * 1024u)
#define WIN_STATE_FIND_RECORD sizeof(win_find_record)

typedef struct win_state_prepared {
    xxemul_windows *process;
    int registry_file_reused;
} win_state_prepared;

typedef struct win_state_binding {
    uint32_t windows_version;
    uint32_t native_amd64;
    uint32_t default_actctx;
    uint32_t api_set_compatibility;
    uint32_t guest_administrator;
    uint64_t managed_limit;
    uint8_t native_dll_count;
    char native_dlls[XXEMUL_WINDOWS_NATIVE_DLL_MAX_NAMES][XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY];
    xxemul_windows_analysis_profile analysis_profile;
} win_state_binding;

static void win_state_clear_pointers(xxemul_windows *p)
{
    size_t i;
    p->emulator = NULL;
    p->fdi = NULL;
    p->clipboard_text = NULL;
    p->process_tree = NULL;
    p->scratch = NULL;
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) p->children[i].emulator = NULL;
    p->multimedia_period_requests = NULL;
    p->registry_file = NULL;
    for (i = 0u; i < p->registry.value_count && i < WIN_REG_VALUES; ++i) p->registry.values[i].data = NULL;
    for (i = 0u; i < 26u; ++i) {
        p->drive_images[i] = NULL;
        p->drive_roots[i] = NULL;
    }
    for (i = 0u; i < WIN_MAX_APIS; ++i) {
        win_api *api = &p->apis[i];
        api->math = NULL;
        api->cpp_export = api->cpp_file = api->cpp_files = api->cpp_pmr = api->cpp_sync = NULL;
        api->cpp_ready = api->abi_ready = 0u;
    }
    for (i = 0u; i < WIN_MAX_MODULES; ++i) {
        p->modules[i].canonical_file = NULL;
        p->modules[i].tls.template_data = NULL;
    }
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        p->handles[i].io = NULL;
        p->handles[i].find = NULL;
        p->handles[i].snapshot = NULL;
        p->handles[i].module_file_data = NULL;
        p->handles[i].mapping_data = NULL;
        p->mapping_views[i].mapping = NULL;
        p->mapping_views[i].pages = NULL;
    }
    p->allocation_blocks = NULL;
    p->heap_index = NULL; /* Lazily rebuilt from the restored allocation blocks. */
    p->threadpool = NULL;
    p->syncstream_mutexes = NULL;
    memset(p->seh_blocks, 0, sizeof(p->seh_blocks));
    p->stdin_ahead = NULL;
    p->stdin_ahead_capacity = 0u;
    for (i = 0u; i < WIN_MAX_CRT_FDS; ++i) {
        p->crt_file_state[i].scan_input = NULL;
        p->crt_file_state[i].out = NULL;
        p->crt_file_state[i].large = NULL;
        p->crt_file_state[i].out_capacity = 0u;
        p->crt_file_state[i].scan_begin = p->crt_file_state[i].scan_end = p->crt_file_state[i].scan_capacity = 0u;
    }
    for (i = 0u; i < WIN_MAX_THREADS; ++i) {
        win_thread_context *thread = &p->threads[i];
        thread->stl_exit_notifications = NULL;
        thread->tp_pool = NULL;
        thread->tp_job = NULL;
        thread->tp_wait = NULL;
        thread->tp_cleanup = NULL;
    }
    p->error_infos = NULL;
    p->memory_pages = NULL;
    p->sparse = NULL;
    p->critical_sections = NULL;
    p->com_proxy_ids = NULL;
    p->apartment = NULL;
#if defined(_WIN32)
    p->type_libraries = NULL;
    p->storage_objects = NULL;
#endif
    p->com_classes = NULL;
    p->shell_links = NULL;
    p->main_tls.template_data = NULL;
    p->registered_messages = NULL;
    p->global_atoms = NULL;
    p->device_pixels = NULL;
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *o = &p->gui_objects[i];
        o->menu_items = NULL;
        o->listbox_items = NULL;
        o->tab_items = NULL;
        o->tree_view = NULL;
        o->dib_section = NULL;
        o->palette_entries = NULL;
        o->dc_states = NULL;
        o->deferred_window_batch = NULL;
        o->clip_region = NULL;
        o->properties = NULL;
        o->region_rects = NULL;
    }
    for (i = 0u; i < WIN_MAX_THREADS; ++i) p->message_boxes[i].picker = NULL;
    for (i = 0u; i < WIN_GUI_DIALOGS; ++i) p->dialogs[i].plan = NULL;
    for (i = 0u; i < WIN_SETUP_INF_FILES; ++i) p->setup_inf[i] = NULL;
    for (i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i) p->setup_queues[i] = NULL;
    for (i = 0u; i < WIN_MAX_THREADS; ++i) p->setup_queue_frames[i] = NULL;
    for (i = 0u; i < WIN_RESOURCE_UPDATE_HANDLES; ++i) p->resource_updates[i] = NULL;
    p->actctx = NULL;
    for (i = 0u; i < sizeof(p->actctx_created) / sizeof(p->actctx_created[0]); ++i) p->actctx_created[i] = NULL;
}

static void win_state_put_blob(xxemul_state_buffer *out, const void *data, uint64_t size)
{
    xxemul_state_put_u64(out, size);
    if (size <= SIZE_MAX) xxemul_state_put(out, data, (size_t)size);
    else out->failed = 1;
}

static void *win_state_get_blob(xxemul_state_cursor *cursor, uint64_t expected, int *present)
{
    uint64_t size = xxemul_state_get_u64(cursor);
    const uint8_t *bytes;
    void *copy;
    if (present) *present = 0;
    if (cursor->failed || size > WIN_STATE_BLOB_LIMIT || (expected != UINT64_MAX && size != expected) || size > SIZE_MAX - 1u) {
        cursor->failed = 1;
        return NULL;
    }
    if (!size) return NULL;
    bytes = xxemul_state_take(cursor, (size_t)size);
    if (!bytes) return NULL;
    copy = malloc((size_t)size + 1u);
    if (!copy) {
        cursor->failed = 1;
        return NULL;
    }
    memcpy(copy, bytes, (size_t)size);
    ((uint8_t *)copy)[size] = 0u;
    if (present) *present = 1;
    return copy;
}

static uint64_t win_state_next_blob_size(const xxemul_state_cursor *cursor)
{
    const uint8_t *p;
    if (cursor->failed || cursor->offset > cursor->size || cursor->size - cursor->offset < 8u) return UINT64_MAX;
    p = cursor->data + cursor->offset;
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8u) | ((uint64_t)p[2] << 16u) | ((uint64_t)p[3] << 24u) |
           ((uint64_t)p[4] << 32u) | ((uint64_t)p[5] << 40u) | ((uint64_t)p[6] << 48u) | ((uint64_t)p[7] << 56u);
}

static void win_state_put_raw(xxemul_state_buffer *out, const void *data, size_t size)
{
    xxemul_state_put(out, data, size);
}

static int win_state_get_raw(xxemul_state_cursor *cursor, void *data, size_t size)
{
    const uint8_t *bytes = xxemul_state_take(cursor, size);
    if (!bytes) return 0;
    memcpy(data, bytes, size);
    return 1;
}

static int win_state_sha_device(xx_io_device *io, uint8_t digest[32], int64_t *size, int64_t *position)
{
    int64_t saved, total;
    if (!io) return 0;
    saved = xx_io_tell(io);
    total = xx_io_total_size(io);
    if (saved < 0 || total < 0) return 0;
    if (!xx_sha256_device(io, 0, total, digest, 32u, NULL)) return 0;
    if (xx_io_seek64(io, saved, SEEK_SET) != 0) return 0;
    if (size) *size = total;
    if (position) *position = saved;
    return 1;
}

static void win_state_make_binding(const xxemul *e, win_state_binding *binding)
{
    memset(binding, 0, sizeof(*binding));
    binding->windows_version = e->windows_version | (uint32_t)e->windows_dep << 8;
    binding->native_amd64 = e->windows_native_amd64 != 0;
    binding->default_actctx = e->windows_default_actctx != 0;
    binding->api_set_compatibility = e->windows_api_set_compatibility != 0;
    binding->guest_administrator = e->windows_guest_administrator != 0;
    binding->managed_limit = e->windows_managed_limit;
    binding->native_dll_count = e->windows_native_dll_count;
    memcpy(binding->native_dlls, e->windows_native_dlls, sizeof(binding->native_dlls));
    binding->analysis_profile = e->windows_analysis_profile;
}

static int win_state_image_digest(const xxemul *e, uint8_t digest[32])
{
    win_state_binding binding;
    xx_sha256_context context;
    if (!e->original_image_hash_valid || !xx_sha256_init(&context)) return 0;
    xx_sha256_update(&context, e->original_image_sha256, sizeof(e->original_image_sha256));
    xx_sha256_update(&context, &e->original_image_size, sizeof(e->original_image_size));
    win_state_make_binding(e, &binding);
    xx_sha256_update(&context, &binding, sizeof(binding));
    return xx_sha256_final(&context, digest, 32u);
}

static int win_state_unsupported_resource(const xxemul_windows *p, char *error, size_t error_size)
{
    size_t i;
    if (p->threadpool || p->syncstream_mutexes) {
        xxemul_state_message(error, error_size, "Windows thread pools and synchronized stream locks cannot be saved yet");
        return 1;
    }
    for (i = 0u; i < WIN_MAX_THREADS; ++i) {
        if (p->threads[i].stl_exit_notifications || (i == p->thread_current ? p->seh_depth : p->threads[i].seh_depth)) {
            xxemul_state_message(error, error_size, "Windows states cannot include pending thread notifications or exception frames");
            return 1;
        }
    }
    for (i = 0u; p->process_tree && i < WIN_MAX_PIPES; ++i) {
        if (p->process_tree->pipes[i].extra) {
            xxemul_state_message(error, error_size, "Windows states cannot include a write that waits for a pipe");
            return 1;
        }
    }
    for (i = 0u; i < WIN_MAX_CRT_FDS; ++i) {
        if (p->crt_file_state[i].scan_end != p->crt_file_state[i].scan_begin) {
            xxemul_state_message(error, error_size, "Windows states cannot include pending formatted file input");
            return 1;
        }
    }
    if (p->native_call_active) {
        xxemul_state_message(error, error_size, "A Windows state cannot be saved during a native API call");
        return 1;
    }
    for (i = 0u; i < 26u; ++i) if (p->drive_images[i]) {
        xxemul_state_message(error, error_size, "Windows states with mounted FAT images are not supported yet");
        return 1;
    }
    if (p->apartment) {
        xxemul_state_message(error, error_size, "Windows states with active COM apartments are not supported yet");
        return 1;
    }
    for (i = 0u; i < WIN_MAX_THREADS; ++i) if (p->setup_queue_frames[i]) {
        xxemul_state_message(error, error_size, "Windows states cannot be saved during a setup-queue callback");
        return 1;
    }
    for (i = 0u; i < WIN_GUI_DIALOGS; ++i) if (p->dialogs[i].plan) {
        xxemul_state_message(error, error_size, "Windows states cannot be saved during a dialog callback");
        return 1;
    }
    for (i = 0u; i < WIN_RESOURCE_UPDATE_HANDLES; ++i) if (p->resource_updates[i]) {
        xxemul_state_message(error, error_size, "Windows states cannot be saved during a native resource update");
        return 1;
    }
#if defined(_WIN32)
    if (p->type_libraries || p->storage_objects) {
        xxemul_state_message(error, error_size, "Windows states with native COM storage are not supported yet");
        return 1;
    }
#endif
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        const win_child_process *child = &p->children[i];
        if (child->active && (!child->emulator || !child->emulator->windows || win_state_unsupported_resource(child->emulator->windows, error, error_size))) return 1;
    }
    return 0;
}

static void win_state_put_wide(xxemul_state_buffer *out, const uint16_t *text)
{
    size_t count = 0u;
    if (!text) {
        xxemul_state_put_u32(out, UINT32_MAX);
        return;
    }
    while (text[count]) ++count;
    xxemul_state_put_u32(out, (uint32_t)count);
    xxemul_state_put(out, text, count * sizeof(*text));
}

static uint16_t *win_state_get_wide(xxemul_state_cursor *cursor, size_t limit)
{
    uint32_t count = xxemul_state_get_u32(cursor);
    const uint8_t *bytes;
    uint16_t *text;
    if (cursor->failed || count == UINT32_MAX) return NULL;
    if (count > limit) {
        cursor->failed = 1;
        return NULL;
    }
    bytes = xxemul_state_take(cursor, (size_t)count * sizeof(uint16_t));
    if (!bytes && count) return NULL;
    text = (uint16_t *)calloc((size_t)count + 1u, sizeof(*text));
    if (!text) {
        cursor->failed = 1;
        return NULL;
    }
    if (count) memcpy(text, bytes, (size_t)count * sizeof(*text));
    return text;
}

static void win_state_save_find(xxemul_state_buffer *out, const win_find_state *find)
{
    win_find_state plain;
    if (!find) {
        xxemul_state_put_u8(out, 0u);
        return;
    }
    xxemul_state_put_u8(out, 1u);
    plain = *find;
    plain.records = NULL;
    plain.capacity = plain.count;
    win_state_put_raw(out, &plain, sizeof(plain));
    win_state_put_blob(out, find->records, (uint64_t)find->count * WIN_STATE_FIND_RECORD);
}

static win_find_state *win_state_load_find(xxemul_state_cursor *cursor)
{
    win_find_state *find;
    int present;
    if (!xxemul_state_get_u8(cursor)) return NULL;
    if (cursor->failed) return NULL;
    find = (win_find_state *)calloc(1u, sizeof(*find));
    if (!find || !win_state_get_raw(cursor, find, sizeof(*find))) {
        free(find);
        cursor->failed = 1;
        return NULL;
    }
    if (find->count > SIZE_MAX / WIN_STATE_FIND_RECORD) {
        free(find);
        cursor->failed = 1;
        return NULL;
    }
    find->records = (win_find_record *)win_state_get_blob(cursor, (uint64_t)find->count * WIN_STATE_FIND_RECORD, &present);
    find->capacity = find->count;
    if (find->index > find->count || (find->count && !present)) {
        free(find->records);
        free(find);
        cursor->failed = 1;
        return NULL;
    }
    return find;
}

static void win_state_save_clip(xxemul_state_buffer *out, const win_gdi_clip_region *clip)
{
    if (!clip) {
        xxemul_state_put_u8(out, 0u);
        return;
    }
    xxemul_state_put_u8(out, 1u);
    xxemul_state_put_u32(out, clip->count);
    win_state_put_raw(out, clip->rects, (size_t)clip->count * sizeof(*clip->rects));
}

static win_gdi_clip_region *win_state_load_clip(xxemul_state_cursor *cursor)
{
    uint32_t count;
    win_gdi_clip_region *clip;
    if (!xxemul_state_get_u8(cursor)) return NULL;
    if (cursor->failed) return NULL;
    count = xxemul_state_get_u32(cursor);
    if (cursor->failed || count > WIN_REGION_MAX_RECTS) {
        cursor->failed = 1;
        return NULL;
    }
    clip = (win_gdi_clip_region *)calloc(1u, sizeof(*clip) + (size_t)count * sizeof(*clip->rects));
    if (!clip || !win_state_get_raw(cursor, clip->rects, (size_t)count * sizeof(*clip->rects))) {
        free(clip);
        cursor->failed = 1;
        return NULL;
    }
    clip->references = 1u;
    clip->count = count;
    return clip;
}

static void win_state_save_gui_object(xxemul_state_buffer *out, const win_gui_object *object)
{
    size_t tree_size = object->tree_view ? sizeof(*object->tree_view) + (size_t)object->tree_view->capacity * sizeof(*object->tree_view->items) : 0u;
    size_t deferred_size = object->deferred_window_batch ? sizeof(*object->deferred_window_batch) +
                         object->deferred_window_batch->capacity * sizeof(*object->deferred_window_batch->positions) : 0u;
    win_state_put_blob(out, object->long_text, object->long_text ? ((uint64_t)object->long_length + 1u) * sizeof(*object->long_text) : 0u);
    win_state_put_blob(out, object->menu_items, (uint64_t)object->menu_count * sizeof(*object->menu_items));
    win_state_put_blob(out, object->listbox_items, (uint64_t)object->listbox_count * sizeof(*object->listbox_items));
    for (uint32_t i = 0u; i < object->listbox_count; ++i)
        win_state_put_blob(out, object->listbox_items[i].text, object->listbox_items[i].text ? ((uint64_t)object->listbox_items[i].length + 1u) * sizeof(uint16_t) : 0u);
    win_state_put_blob(out, object->tab_items, (uint64_t)object->tab_count * sizeof(*object->tab_items));
    win_state_put_blob(out, object->tree_view, tree_size);
    xxemul_state_put_u8(out, object->dib_section != NULL);
    if (object->dib_section) win_state_put_raw(out, object->dib_section, sizeof(*object->dib_section));
    xxemul_state_put_u8(out, object->palette_entries != NULL);
    if (object->palette_entries) win_state_put_raw(out, object->palette_entries, 256u * sizeof(*object->palette_entries));
    xxemul_state_put_u64(out, object->dc_state_count);
    for (size_t i = 0u; i < object->dc_state_count; ++i) {
        win_gdi_dc_state plain = object->dc_states[i];
        plain.clip_region = NULL;
        win_state_put_raw(out, &plain, sizeof(plain));
        win_state_save_clip(out, object->dc_states[i].clip_region);
    }
    win_state_put_blob(out, object->deferred_window_batch, deferred_size);
    win_state_save_clip(out, object->clip_region);
    xxemul_state_put_u8(out, object->properties != NULL);
    if (object->properties) win_state_put_raw(out, object->properties, WIN_WINDOW_PROPERTIES * sizeof(*object->properties));
    win_state_put_blob(out, object->region_rects, (uint64_t)object->region_count * sizeof(*object->region_rects));
}

static int win_state_load_gui_object(xxemul_state_cursor *cursor, win_gui_object *object)
{
    int present;
    if (object->menu_count > WIN_STATE_BLOB_LIMIT / sizeof(*object->menu_items) ||
        object->listbox_count > WIN_STATE_BLOB_LIMIT / sizeof(*object->listbox_items) ||
        object->tab_count > WIN_STATE_BLOB_LIMIT / sizeof(*object->tab_items) ||
        object->region_count > WIN_STATE_BLOB_LIMIT / sizeof(*object->region_rects)) return 0;
    object->long_text = (uint16_t *)win_state_get_blob(cursor, object->long_length ? ((uint64_t)object->long_length + 1u) * sizeof(*object->long_text) : 0u, &present);
    if (present ? object->long_length <= 255u || object->long_text[object->long_length] : object->long_length != 0u) return 0;
    object->menu_items = (win_menu_item *)win_state_get_blob(cursor, (uint64_t)object->menu_count * sizeof(*object->menu_items), NULL);
    object->listbox_items = (win_listbox_item *)win_state_get_blob(cursor, (uint64_t)object->listbox_count * sizeof(*object->listbox_items), NULL);
    for (uint32_t i = 0u; object->listbox_items && i < object->listbox_count; ++i) object->listbox_items[i].text = NULL;
    for (uint32_t i = 0u; object->listbox_items && i < object->listbox_count; ++i) {
        win_listbox_item *item = &object->listbox_items[i];
        item->text = (uint16_t *)win_state_get_blob(cursor, win_state_next_blob_size(cursor) ? ((uint64_t)item->length + 1u) * sizeof(*item->text) : 0u, &present);
        if (present ? item->text[item->length] != 0u : item->length != 0u) return 0;
    }
    object->tab_items = (win_tab_item *)win_state_get_blob(cursor, (uint64_t)object->tab_count * sizeof(*object->tab_items), NULL);
    {
        uint64_t stored_size = win_state_next_blob_size(cursor);
        object->tree_view = (struct win_tree_view *)win_state_get_blob(cursor, UINT64_MAX, &present);
        if (present) {
            if (stored_size < sizeof(*object->tree_view)) return 0;
            if (object->tree_view->capacity > WIN_TREE_LIMIT || object->tree_view->count > object->tree_view->capacity ||
                stored_size != (uint64_t)sizeof(*object->tree_view) + (uint64_t)object->tree_view->capacity * sizeof(*object->tree_view->items)) return 0;
        }
    }
    if (xxemul_state_get_u8(cursor)) {
        object->dib_section = (win_dib_section *)malloc(sizeof(*object->dib_section));
        if (!object->dib_section || !win_state_get_raw(cursor, object->dib_section, sizeof(*object->dib_section))) return 0;
    }
    if (xxemul_state_get_u8(cursor)) {
        object->palette_entries = (uint32_t *)malloc(256u * sizeof(*object->palette_entries));
        if (!object->palette_entries || !win_state_get_raw(cursor, object->palette_entries, 256u * sizeof(*object->palette_entries))) return 0;
    }
    if (xxemul_state_get_u64(cursor) != object->dc_state_count || object->dc_state_count > 4096u) return 0;
    if (object->dc_state_count) {
        object->dc_states = (win_gdi_dc_state *)calloc(object->dc_state_count, sizeof(*object->dc_states));
        if (!object->dc_states) return 0;
    }
    object->dc_state_capacity = object->dc_state_count;
    for (size_t i = 0u; i < object->dc_state_count; ++i) {
        if (!win_state_get_raw(cursor, &object->dc_states[i], sizeof(*object->dc_states))) return 0;
        object->dc_states[i].clip_region = win_state_load_clip(cursor);
    }
    {
        uint64_t stored_size = win_state_next_blob_size(cursor);
        object->deferred_window_batch = (win_deferred_window_batch *)win_state_get_blob(cursor, UINT64_MAX, &present);
        if (present) {
            if (stored_size < sizeof(*object->deferred_window_batch)) return 0;
            if (object->deferred_window_batch->count > object->deferred_window_batch->capacity ||
                object->deferred_window_batch->capacity > 4096u || object->deferred_window_batch->next > object->deferred_window_batch->count ||
                stored_size != (uint64_t)sizeof(*object->deferred_window_batch) +
                               (uint64_t)object->deferred_window_batch->capacity * sizeof(*object->deferred_window_batch->positions)) return 0;
        }
    }
    object->clip_region = win_state_load_clip(cursor);
    if (xxemul_state_get_u8(cursor)) {
        object->properties = (win_window_property *)malloc(WIN_WINDOW_PROPERTIES * sizeof(*object->properties));
        if (!object->properties || !win_state_get_raw(cursor, object->properties, WIN_WINDOW_PROPERTIES * sizeof(*object->properties))) return 0;
    }
    object->region_rects = (win_region_rect *)win_state_get_blob(cursor, (uint64_t)object->region_count * sizeof(*object->region_rects), NULL);
    return !cursor->failed;
}

static void win_state_save_inf(xxemul_state_buffer *out, const win_setup_inf *inf)
{
    win_setup_inf plain;
    if (!inf) {
        xxemul_state_put_u8(out, 0u);
        return;
    }
    xxemul_state_put_u8(out, 1u);
    plain = *inf;
    plain.data = NULL;
    plain.lines = NULL;
    plain.appended = NULL;
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) plain.directories[i].path = NULL;
    win_state_put_raw(out, &plain, sizeof(plain));
    xxemul_state_put_string(out, inf->data ? inf->data : "");
    for (size_t i = 0u; i < inf->count; ++i) {
        xxemul_state_put_string(out, inf->lines[i].section);
        xxemul_state_put_string(out, inf->lines[i].key);
        xxemul_state_put_string(out, inf->lines[i].fields);
    }
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) xxemul_state_put_string(out, inf->directories[i].path);
    win_state_save_inf(out, inf->appended);
}

static win_setup_inf *win_state_load_inf(xxemul_state_cursor *cursor, unsigned depth)
{
    win_setup_inf *inf;
    int present;
    if (!xxemul_state_get_u8(cursor)) return NULL;
    if (cursor->failed) return NULL;
    if (depth >= 16u) { cursor->failed = 1; return NULL; }
    inf = (win_setup_inf *)calloc(1u, sizeof(*inf));
    if (!inf || !win_state_get_raw(cursor, inf, sizeof(*inf))) goto fail;
    inf->data = NULL;
    inf->lines = NULL;
    inf->appended = NULL;
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) inf->directories[i].path = NULL;
    inf->data = xxemul_state_get_string(cursor, WIN_INF_FILE_LIMIT, &present);
    if (!present || inf->count > WIN_INF_LINE_LIMIT) goto fail;
    inf->lines = (win_setup_inf_line *)calloc(inf->count ? inf->count : 1u, sizeof(*inf->lines));
    if (!inf->lines) goto fail;
    for (size_t i = 0u; i < inf->count; ++i) {
        inf->lines[i].section = xxemul_state_get_string(cursor, WIN_INF_FILE_LIMIT, NULL);
        inf->lines[i].key = xxemul_state_get_string(cursor, WIN_INF_FILE_LIMIT, NULL);
        inf->lines[i].fields = xxemul_state_get_string(cursor, WIN_INF_FILE_LIMIT, NULL);
    }
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i)
        inf->directories[i].path = xxemul_state_get_string(cursor, 2048u, NULL);
    inf->appended = win_state_load_inf(cursor, depth + 1u);
    if (cursor->failed) goto fail;
    return inf;
fail:
    if (inf) {
        if (inf->lines) for (size_t i = 0u; i < inf->count; ++i) {
            free(inf->lines[i].section);
            free(inf->lines[i].key);
            free(inf->lines[i].fields);
        }
        free(inf->lines);
        free(inf->data);
        for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) free(inf->directories[i].path);
        win_setup_inf_destroy(inf->appended);
    }
    free(inf);
    cursor->failed = 1;
    return NULL;
}

static void win_state_release_gui(win_gui_object *object)
{
    if (object->dc_states) for (size_t i = 0u; i < object->dc_state_count; ++i) win_gdi_release_clip(object->dc_states[i].clip_region);
    free(object->dc_states);
    win_gdi_release_clip(object->clip_region);
    free(object->menu_items);
    free(object->long_text);
    win_listbox_release(object);
    free(object->tab_items);
    free(object->tree_view);
    free(object->dib_section);
    free(object->palette_entries);
    free(object->deferred_window_batch);
    free(object->properties);
    free(object->region_rects);
}

static void win_state_release_inf(win_setup_inf *inf)
{
    if (!inf) return;
    win_state_release_inf(inf->appended);
    for (uint32_t i = 0u; i < inf->count; ++i) {
        free(inf->lines[i].section);
        free(inf->lines[i].key);
        free(inf->lines[i].fields);
    }
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) free(inf->directories[i].path);
    free(inf->lines);
    free(inf->data);
    free(inf);
}

/* Free only allocations and IO owned by a detached/replaced process. This is
 * deliberately not xxemul_windows_destroy(): no mapping flush, TLS callback,
 * scratch-file deletion or frontend-visible action is allowed. */
static void win_state_release(xxemul_windows *p, int serialized);
static void win_state_destroy_detached(xxemul *emulator)
{
    if (!emulator) return;
    if (emulator->windows) {
        win_state_release(emulator->windows, 1);
        win_release_process(emulator->windows);
        emulator->windows = NULL;
    }
    xxemul_destroy(emulator);
}

static void win_state_release(xxemul_windows *p, int serialized)
{
    size_t i, blocks;
    if (!p) return;
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        if (p->children[i].active && p->children[i].emulator) {
            xxemul *child = p->children[i].emulator;
            p->children[i].emulator = NULL;
            if (serialized) win_state_destroy_detached(child);
            else if (child->windows) {
                win_state_release(child->windows, 0);
                win_release_process(child->windows);
                child->windows = NULL;
                xxemul_destroy(child);
            } else xxemul_destroy(child);
        }
    }
    if (p->tree_owner) win_process_tree_free(p->process_tree);
    p->process_tree = NULL;
    if (p->fdi) {
        while (p->fdi->frames) {
            win_fdi_frame *frame = p->fdi->frames;
            p->fdi->frames = frame->next;
            free(frame->cabinet);
            free(frame->file);
            free(frame);
        }
        free(p->fdi);
    }
    for (i = 0u; i < p->registry.value_count && i < WIN_REG_VALUES; ++i) free(p->registry.values[i].data);
    win_registry_file_close(p->registry_file);
    for (i = 0u; i < 26u; ++i) {
        if (p->drive_images[i]) xxemul_fat_close(p->drive_images[i]);
        free(p->drive_roots[i]);
    }
    for (i = 0u; i < p->module_count && i < WIN_MAX_MODULES; ++i) {
        free(p->modules[i].canonical_file);
        free(p->modules[i].tls.template_data);
    }
    free(p->main_tls.template_data);
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        if (p->handles[i].io) xx_io_close(p->handles[i].io);
        else free(p->handles[i].module_file_data);
        if (p->handles[i].find) {
            free(p->handles[i].find->records);
            free(p->handles[i].find);
        }
        free(p->handles[i].snapshot);
        free(p->handles[i].mapping_data);
        free(p->mapping_views[i].pages);
    }
    blocks = p->allocation_count / WIN_ALLOCATION_BLOCK_SIZE + (p->allocation_count % WIN_ALLOCATION_BLOCK_SIZE != 0u);
    win_heap_index_destroy(p);
    if (p->allocation_blocks) {
        for (i = 0u; i < blocks; ++i) free(p->allocation_blocks[i]);
        free(p->allocation_blocks);
    }
    free(p->error_infos);
    free(p->memory_pages);
    if (p->sparse) for (i = 0u; i < p->sparse_count; ++i) {
        win_sparse *s = &p->sparse[i];
        if (s->chunks && !s->flat) for (size_t j = 0u; j < (size_t)(s->size / WIN_SPARSE_CHUNK); ++j) free(s->chunks[j]);
        free(s->flat);
        free(s->chunks);
        free(s->pages);
    }
    free(p->sparse);
    free(p->critical_sections);
    free(p->com_proxy_ids);
    free(p->com_classes);
    while (p->shell_links) {
        win_shell_link *link = p->shell_links;
        p->shell_links = link->next;
        free(link);
    }
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) win_state_release_gui(&p->gui_objects[i]);
    free(p->device_pixels);
    for (i = 0u; i < WIN_MAX_THREADS; ++i) if (p->message_boxes[i].picker) {
        free(p->message_boxes[i].picker->list.records);
        free(p->message_boxes[i].picker);
    }
    for (i = 0u; i < WIN_GUI_DIALOGS; ++i) free(p->dialogs[i].plan);
    for (i = 0u; i < WIN_SETUP_INF_FILES; ++i) {
        if (serialized) win_state_release_inf(p->setup_inf[i]);
        else win_setup_inf_destroy(p->setup_inf[i]);
    }
    for (i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i) win_setup_queue_release(p->setup_queues[i]);
    for (i = 0u; i < WIN_RESOURCE_UPDATE_HANDLES; ++i) free(p->resource_updates[i]);
    free(p->actctx);
    for (i = 0u; i < sizeof(p->actctx_created) / sizeof(p->actctx_created[0]); ++i) free(p->actctx_created[i]);
    free(p->multimedia_period_requests);
    if (p->registered_messages) {
        for (i = 0u; i < p->registered_messages->count && i < WIN_REGISTERED_MESSAGES; ++i) free(p->registered_messages->entries[i].name);
        free(p->registered_messages);
    }
    if (p->global_atoms) {
        for (i = 0u; i < p->global_atoms->count && i < 0x4000u; ++i) free(p->global_atoms->entries[i].name);
        free(p->global_atoms);
    }
    if (p->scratch) {
        for (i = 0u; i < p->scratch->entry_count; ++i) {
            free(p->scratch->entries[i].path);
            free(p->scratch->entries[i].related_path);
        }
        free(p->scratch->entries);
        free(p->scratch);
    }
    free(p->clipboard_text);
    free(p->stdin_ahead);
    for (i = 0u; i < WIN_MAX_CRT_FDS; ++i) {
        free(p->crt_file_state[i].out);
        free(p->crt_file_state[i].large);
    }
    memset(p, 0, sizeof(*p));
}

xxemul_status xxemul_windows_state_save(xxemul *emulator, xxemul_state_buffer *out, char *error, size_t error_size)
{
    xxemul_windows *p = emulator ? emulator->windows : NULL;
    xxemul_windows *copy;
    uint8_t digest[32];
    size_t i, j;
    if (!p) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_state_unsupported_resource(p, error, error_size)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (!win_state_image_digest(emulator, digest)) {
        xxemul_state_message(error, error_size, "The original Windows image is not available for state binding");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    copy = (xxemul_windows *)malloc(sizeof(*copy));
    if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(copy, p, sizeof(*copy));
    win_state_clear_pointers(copy);
    xxemul_state_put_u32(out, WIN_STATE_VERSION);
    xxemul_state_put_u32(out, (uint32_t)sizeof(*copy));
    win_state_put_raw(out, copy, sizeof(*copy));
    free(copy);
    win_state_put_raw(out, digest, sizeof(digest));
    for (i = 0u; i < p->module_count; ++i) {
        win_state_put_blob(out, p->modules[i].canonical_file, p->modules[i].canonical_file_size);
        win_state_put_blob(out, p->modules[i].tls.template_data, p->modules[i].tls.data_size);
    }
    win_state_put_blob(out, p->main_tls.template_data, p->main_tls.data_size);
    for (i = 0u; i < p->registry.value_count; ++i) win_state_put_blob(out, p->registry.values[i].data, p->registry.values[i].size);
    win_state_put_blob(out, p->clipboard_text, p->clipboard_size);
    win_state_put_blob(out, p->stdin_ahead, p->stdin_ahead_size);
    for (i = 0u; i < WIN_MAX_CRT_FDS; ++i) {
        if (p->crt_file_state[i].out_used) win_state_put_blob(out, p->crt_file_state[i].out, p->crt_file_state[i].out_used);
        if (p->crt_file_state[i].large_capacity) win_state_put_blob(out, p->crt_file_state[i].large, p->crt_file_state[i].large_capacity);
    }
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        const win_handle *h = &p->handles[i];
        int64_t size = 0u, position = 0u;
        xxemul_state_put_u8(out, h->in_use != 0u);
        if (!h->in_use) continue;
        xxemul_state_put_u8(out, h->io != NULL);
        xxemul_state_put_u8(out, h->module_file_data != NULL);
        if (h->io && h->module_file_data) {
            size = xx_io_total_size(h->io);
            position = xx_io_tell(h->io);
            if (size < 0 || position < 0 || (uint64_t)size > WIN_STATE_BLOB_LIMIT) goto io_error;
            win_state_put_blob(out, h->module_file_data, (uint64_t)size);
            xxemul_state_put_u64(out, (uint64_t)position);
        } else if (h->io) {
            xx_io_device *host;
            if (!h->file_path[0]) goto unsupported_io;
            host = xx_io_file_open(h->file_path, "rb");
            if (!host || !win_state_sha_device(host, digest, &size, &position)) {
                if (host) xx_io_close(host);
                goto io_error;
            }
            xx_io_close(host);
            position = xx_io_tell(h->io);
            if (position < 0) goto io_error;
            xxemul_state_put_u64(out, (uint64_t)size);
            xxemul_state_put_u64(out, (uint64_t)position);
            win_state_put_raw(out, digest, 32u);
        }
        win_state_save_find(out, h->find);
        xxemul_state_put_u8(out, h->snapshot != NULL);
        if (h->snapshot) win_state_put_raw(out, h->snapshot, sizeof(*h->snapshot));
        win_state_put_blob(out, h->mapping_data, h->mapping_size);
    }
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        const win_mapped_view *view = &p->mapping_views[i];
        if (!view->active) continue;
        if (!view->mapping || view->mapping < p->handles || view->mapping >= p->handles + WIN_MAX_HANDLES) goto malformed;
        xxemul_state_put_u32(out, (uint32_t)(view->mapping - p->handles));
        win_state_put_blob(out, view->pages, (uint64_t)view->page_count * sizeof(*view->pages));
    }
    xxemul_state_put_u64(out, p->allocation_count);
    for (i = 0u; i < p->allocation_count / WIN_ALLOCATION_BLOCK_SIZE + (p->allocation_count % WIN_ALLOCATION_BLOCK_SIZE != 0u); ++i)
        win_state_put_raw(out, p->allocation_blocks[i], sizeof(*p->allocation_blocks[i]));
    if (p->error_info_count) win_state_put_raw(out, p->error_infos, p->error_info_count * sizeof(*p->error_infos));
    if (p->memory_page_count) win_state_put_raw(out, p->memory_pages, p->memory_page_count * sizeof(*p->memory_pages));
    for (i = 0u; i < p->sparse_count; ++i) {
        const win_sparse *s = &p->sparse[i];
        win_sparse plain = *s;
        size_t pages = (size_t)(s->size / 4096u), chunks = (size_t)(s->size / WIN_SPARSE_CHUNK);
        plain.pages = NULL;
        plain.chunks = NULL;
        plain.flat = NULL;
        win_state_put_raw(out, &plain, sizeof(plain));
        win_state_put_raw(out, s->pages, pages * sizeof(*s->pages));
        xxemul_state_put_u8(out, s->flat != NULL);
        if (s->flat) win_state_put_blob(out, s->flat, s->size);
        else for (j = 0u; j < chunks; ++j) {
            xxemul_state_put_u8(out, s->chunks[j] != NULL);
            if (s->chunks[j]) win_state_put_raw(out, s->chunks[j], (size_t)WIN_SPARSE_CHUNK);
        }
    }
    if (p->critical_section_count) win_state_put_raw(out, p->critical_sections, p->critical_section_count * sizeof(*p->critical_sections));
    if (p->com_proxy_count) win_state_put_raw(out, p->com_proxy_ids, p->com_proxy_count * sizeof(*p->com_proxy_ids));
    if (p->com_class_count) win_state_put_raw(out, p->com_classes, p->com_class_count * sizeof(*p->com_classes));
    xxemul_state_put_u32(out, p->multimedia_period_requests != NULL);
    if (p->multimedia_period_requests) win_state_put_raw(out, p->multimedia_period_requests, ((size_t)UINT16_MAX + 1u) * sizeof(*p->multimedia_period_requests));
    win_state_put_blob(out, p->device_pixels, (uint64_t)p->device_pixel_capacity * sizeof(*p->device_pixels));
    xxemul_state_put_u8(out, p->registered_messages != NULL);
    if (p->registered_messages) {
        xxemul_state_put_u32(out, p->registered_messages->count);
        win_state_put_raw(out, p->registered_messages->buckets, sizeof(p->registered_messages->buckets));
        for (i = 0u; i < p->registered_messages->count; ++i) {
            win_registered_message plain = p->registered_messages->entries[i];
            plain.name = NULL;
            win_state_put_raw(out, &plain, sizeof(plain));
            win_state_put_wide(out, p->registered_messages->entries[i].name);
        }
    }
    xxemul_state_put_u8(out, p->global_atoms != NULL);
    if (p->global_atoms) {
        xxemul_state_put_u32(out, p->global_atoms->count);
        xxemul_state_put_u16(out, p->global_atoms->free_head);
        win_state_put_raw(out, p->global_atoms->buckets, sizeof(p->global_atoms->buckets));
        for (i = 0u; i < p->global_atoms->count; ++i) {
            win_global_atom plain = p->global_atoms->entries[i];
            plain.name = NULL;
            win_state_put_raw(out, &plain, sizeof(plain));
            win_state_put_wide(out, p->global_atoms->entries[i].name);
        }
    }
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) win_state_save_gui_object(out, &p->gui_objects[i]);
    for (i = 0u; i < WIN_MAX_THREADS; ++i) {
        const win_file_picker *picker = p->message_boxes[i].picker;
        xxemul_state_put_u8(out, picker != NULL);
        if (picker) {
            win_file_picker plain = *picker;
            plain.note = NULL;
            plain.list.records = NULL;
            win_state_put_raw(out, &plain, sizeof(plain));
            win_state_put_blob(out, picker->list.records, (uint64_t)picker->list.count * WIN_STATE_FIND_RECORD);
        }
    }
    for (i = 0u; i < WIN_SETUP_INF_FILES; ++i) win_state_save_inf(out, p->setup_inf[i]);
    for (i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i) {
        const win_setup_file_queue *queue = p->setup_queues[i];
        xxemul_state_put_u8(out, queue != NULL);
        if (!queue) continue;
        xxemul_state_put_u64(out, queue->count);
        xxemul_state_put_u32(out, queue->handle);
        xxemul_state_put_u32(out, (uint32_t)queue->committing);
        for (j = 0u; j < queue->count; ++j) {
            xxemul_state_put_string(out, queue->copies[j].source);
            xxemul_state_put_string(out, queue->copies[j].target);
            xxemul_state_put_u32(out, queue->copies[j].style);
        }
    }
    xxemul_state_put_u8(out, p->actctx != NULL);
    if (p->actctx) win_state_put_raw(out, p->actctx, sizeof(*p->actctx));
    for (i = 0u; i < sizeof(p->actctx_created) / sizeof(p->actctx_created[0]); ++i) {
        xxemul_state_put_u8(out, p->actctx_created[i] != NULL);
        if (p->actctx_created[i]) win_state_put_raw(out, p->actctx_created[i], sizeof(*p->actctx_created[i]));
    }
    {
        const win_shell_link *link = emulator->windows->shell_links;
        uint32_t count = 0u;
        while (link && count < WIN_LINK_LIMIT) { ++count; link = link->next; }
        if (link) goto malformed;
        xxemul_state_put_u32(out, count);
        for (link = emulator->windows->shell_links; link; link = link->next) {
            win_shell_link plain = *link;
            plain.next = NULL;
            win_state_put_raw(out, &plain, sizeof(plain));
        }
    }
    xxemul_state_put_u8(out, p->fdi != NULL);
    if (p->fdi) {
        win_state_put_raw(out, p->fdi->contexts, sizeof(p->fdi->contexts));
        xxemul_state_put_u32(out, 0u); /* Frame lists are accepted only when empty. */
        if (p->fdi->frames) goto unsupported_io;
    }
    xxemul_state_put_u8(out, p->scratch != NULL);
    if (p->scratch) {
        win_scratch plain = *p->scratch;
        plain.entries = NULL;
        win_state_put_raw(out, &plain, sizeof(plain));
        for (i = 0u; i < p->scratch->entry_count; ++i) {
            win_scratch_entry plain_entry = p->scratch->entries[i];
            plain_entry.path = plain_entry.related_path = NULL;
            win_state_put_raw(out, &plain_entry, sizeof(plain_entry));
            xxemul_state_put_string(out, p->scratch->entries[i].path);
            xxemul_state_put_string(out, p->scratch->entries[i].related_path);
        }
    }
    if (p->registry_file) {
        xxemul_state_put_u8(out, 1u);
#if defined(_WIN32)
        xxemul_state_message(error, error_size, "Native registry files cannot be serialized by this build yet");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
#else
        xxemul_state_put_string(out, p->registry_file->path);
#endif
    } else xxemul_state_put_u8(out, 0u);

    /* A process tree is a forest of independent machines sharing one root
     * transaction. Each child carries its own CORE/RAM/Windows payload; host
     * pointers and callbacks are rebuilt only after every child validates. */
    xxemul_state_put_u8(out, p->tree_owner != 0u);
    if (p->tree_owner) {
        win_process_tree *plain;
        if (!p->process_tree || p->process_tree->root != p || p->process_depth || !p->process_tree->processes ||
            p->process_tree->processes > 8u || !win_pipe_validate_tree(p)) goto malformed;
        plain = (win_process_tree *)malloc(sizeof(*plain));
        if (!plain) return XXEMUL_STATUS_OUT_OF_MEMORY;
        *plain = *p->process_tree;
        plain->root = NULL;
        win_state_put_raw(out, plain, sizeof(*plain));
        free(plain);
    } else if (p->process_depth > 4u) goto malformed;
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        const win_child_process *child = &p->children[i];
        xxemul_state_buffer ram = {0}, windows = {0};
        xxemul *core = NULL;
        xxemul_status child_status = XXEMUL_STATUS_OK;
        xxemul_state_put_u8(out, child->active != 0u);
        if (!child->active) continue;
        if (!child->emulator || !child->emulator->windows || child->emulator->in_step) goto malformed;
        core = (xxemul *)malloc(sizeof(*core));
        if (!core) goto child_no_memory;
        memcpy(core, child->emulator, sizeof(*core));
        xxemul_state_clear_host_fields(core);
        xxemul_state_scrub(core);
        win_state_put_blob(out, core, XXEMUL_STATE_CORE_SIZE);
        free(core);
        core = NULL;
        xxemul_state_put_memory(&ram, child->emulator->region_data, child->emulator->region_size);
        if (ram.failed) goto child_no_memory;
        win_state_put_blob(out, ram.data, ram.size);
        xxemul_state_buffer_free(&ram);
        child_status = xxemul_windows_state_save(child->emulator, &windows, error, error_size);
        if (child_status != XXEMUL_STATUS_OK) {
            xxemul_state_buffer_free(&windows);
            return child_status;
        }
        win_state_put_blob(out, windows.data, windows.size);
        xxemul_state_buffer_free(&windows);
        continue;
child_no_memory:
        free(core);
        xxemul_state_buffer_free(&ram);
        xxemul_state_buffer_free(&windows);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    return out->failed ? XXEMUL_STATUS_OUT_OF_MEMORY : XXEMUL_STATUS_OK;
io_error:
    xxemul_state_message(error, error_size, "Cannot read a host file belonging to the Windows process");
    return XXEMUL_STATUS_IO_ERROR;
unsupported_io:
    xxemul_state_message(error, error_size, "The Windows process has a host resource that cannot be saved safely");
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
malformed:
    xxemul_state_message(error, error_size, "The Windows process has inconsistent owned-resource metadata");
    return XXEMUL_STATUS_INVALID_IMAGE;
}

void xxemul_windows_state_discard(void *opaque)
{
    win_state_prepared *prepared = (win_state_prepared *)opaque;
    if (!prepared) return;
    if (prepared->process) {
        if (prepared->registry_file_reused) prepared->process->registry_file = NULL;
        win_state_release(prepared->process, 1);
        win_release_process(prepared->process);
    }
    free(prepared);
}

static xxemul_status win_state_prepare_tree(xxemul *emulator, const uint8_t *data, size_t size, void **result,
                                            char *error, size_t error_size, win_process_tree *shared_tree, unsigned depth);

static int win_state_copy_roots(xxemul_windows *target, const xxemul_windows *source)
{
    for (size_t i = 0u; i < 26u; ++i) if (source->drive_roots[i]) {
        size_t length = strlen(source->drive_roots[i]);
        target->drive_roots[i] = (char *)malloc(length + 1u);
        if (!target->drive_roots[i]) return 0;
        memcpy(target->drive_roots[i], source->drive_roots[i], length + 1u);
    }
    return 1;
}

static xxemul_status win_state_load_child(xxemul_state_cursor *cursor, xxemul_windows *parent, size_t index,
                                          char *error, size_t error_size)
{
    win_child_process *slot = &parent->children[index];
    uint8_t *core_bytes = NULL, *ram = NULL, *windows = NULL;
    uint64_t ram_size = 0u, windows_size = 0u;
    xxemul *child = NULL, *shadow = NULL;
    void *prepared = NULL;
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    int present = 0, ram_present = 0, windows_present = 0;
    if (xxemul_state_get_u8(cursor) != (slot->active != 0u)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!slot->active) return cursor->failed ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_OK;
    core_bytes = (uint8_t *)win_state_get_blob(cursor, XXEMUL_STATE_CORE_SIZE, &present);
    ram_size = win_state_next_blob_size(cursor);
    ram = (uint8_t *)win_state_get_blob(cursor, UINT64_MAX, &ram_present);
    windows_size = win_state_next_blob_size(cursor);
    windows = (uint8_t *)win_state_get_blob(cursor, UINT64_MAX, &windows_present);
    if (!present || !ram_present || !windows_present || cursor->failed || ram_size > SIZE_MAX || windows_size > SIZE_MAX) goto done;
    {
        shadow = (xxemul *)malloc(sizeof(*shadow));
        if (!shadow) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
        memcpy(shadow, core_bytes, XXEMUL_STATE_CORE_SIZE);
        if (shadow->in_step) goto done;
        child = xxemul_create_empty(shadow->arch, shadow->mode, shadow->region_address, shadow->region_size, &status);
        if (!child) goto done;
        if (shadow->arch == XXEMUL_ARCH_X86) {
            xxemul_state_normalize_x87(shadow);
        }
        xxemul_state_copy_host_fields(shadow, child);
        memcpy(child, shadow, sizeof(*child));
        free(shadow);
        shadow = NULL;
        status = XXEMUL_STATUS_INVALID_IMAGE;
        if (!xxemul_state_get_ram(ram, (size_t)ram_size, child->region_size, child->region_data)) goto done;
    }
    status = win_state_prepare_tree(child, windows, (size_t)windows_size, &prepared, error, error_size, parent->process_tree,
                                    parent->process_depth + 1u);
    if (status != XXEMUL_STATUS_OK) goto done;
    xxemul_windows_state_commit(child, prepared);
    prepared = NULL;
    if (!win_state_copy_roots(child->windows, parent)) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
    slot->emulator = child;
    child = NULL;
    status = XXEMUL_STATUS_OK;
done:
    free(shadow);
    if (prepared) xxemul_windows_state_discard(prepared);
    if (child) {
        if (child->windows) win_state_destroy_detached(child);
        else xxemul_destroy(child);
    }
    free(core_bytes);
    free(ram);
    free(windows);
    return status;
}

static int win_state_measure_tree(const xxemul_windows *process, const xxemul *emulator, uint32_t *processes, uint64_t *memory)
{
    if (!process || !emulator || *processes >= 8u || emulator->region_size > UINT64_C(0x10000000) - *memory) return 0;
    ++*processes;
    *memory += emulator->region_size;
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        const win_child_process *child = &process->children[i];
        if (child->active && (!child->emulator || !win_state_measure_tree(child->emulator->windows, child->emulator, processes, memory))) return 0;
    }
    return 1;
}

static xxemul_status win_state_prepare_tree(xxemul *emulator, const uint8_t *data, size_t size, void **result,
                                            char *error, size_t error_size, win_process_tree *shared_tree, unsigned depth)
{
    xxemul_state_cursor cursor = {data, size, 0u, 0};
    xxemul_windows *live = emulator ? emulator->windows : NULL;
    xxemul_windows *p = NULL;
    win_state_prepared *prepared = NULL;
    const uint8_t *raw;
    uint8_t digest[32], saved_digest[32];
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    const char *problem = "The Windows process state is malformed";
    uint64_t sparse_total = 0u;
    size_t i, j;
    *result = NULL;
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (live && win_state_unsupported_resource(live, error, error_size)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (xxemul_state_get_u32(&cursor) != WIN_STATE_VERSION || xxemul_state_get_u32(&cursor) != (uint32_t)sizeof(*p) ||
        !(raw = xxemul_state_take(&cursor, sizeof(*p)))) {
        xxemul_state_message(error, error_size, "The Windows state was written by a different emulator build");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    prepared = (win_state_prepared *)calloc(1u, sizeof(*prepared));
#if defined(_WIN32)
    p = (xxemul_windows *)VirtualAlloc(NULL, sizeof(*p), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    p = (xxemul_windows *)malloc(sizeof(*p));
#endif
    if (!prepared || !p) {
        free(prepared);
        if (p) {
#if defined(_WIN32)
            VirtualFree(p, 0u, MEM_RELEASE);
#else
            free(p);
#endif
        }
        xxemul_state_message(error, error_size, "Out of memory while loading the Windows process");
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    prepared->process = p;
    memcpy(p, raw, sizeof(*p));
    if (!memchr(p->console_title, 0, sizeof(p->console_title)) ||
        win_le16(p->console_input_exe + sizeof(p->console_input_exe) - 2u) != 0u ||
        p->crt_max_stdio < 3u || p->crt_max_stdio > WIN_MAX_CRT_FDS ||
        p->module_count > WIN_MAX_MODULES || p->registry.value_count > WIN_REG_VALUES || p->registry.key_count > WIN_REG_KEYS ||
        p->process_tree || p->native_call_active || p->apartment || p->error_info_count > 65536u || p->tree_owner > 1u || depth > 4u || p->process_depth != depth ||
        (live ? p->memory_page_count != live->memory_page_count : p->memory_page_count != (emulator->region_size + 4095u) / 4096u) ||
        p->sparse_count > 4096u || p->sparse_reserved > WIN_SPARSE_MAX_RESERVED ||
        p->critical_section_count > 65536u || p->com_proxy_count > 65536u || p->com_class_count > 65536u ||
        p->device_pixel_capacity > WIN_STATE_BLOB_LIMIT / sizeof(uint32_t) || p->mapping_view_count > WIN_MAX_HANDLES) goto failed;
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) if (p->children[i].emulator) goto failed;
    for (i = 0u; i < WIN_MAX_THREADS; ++i) if (p->setup_queue_frames[i]) goto failed;
    for (i = 0u; i < WIN_GUI_DIALOGS; ++i) if (p->dialogs[i].plan) goto failed;
    for (i = 0u; i < WIN_RESOURCE_UPDATE_HANDLES; ++i) if (p->resource_updates[i]) goto failed;
    win_state_clear_pointers(p);
    if (!win_state_get_raw(&cursor, saved_digest, sizeof(saved_digest)) || !win_state_image_digest(emulator, digest) ||
        memcmp(saved_digest, digest, sizeof(digest)) != 0) {
        xxemul_state_message(error, error_size, "The state belongs to another Windows image or another set of Windows options");
        status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        problem = NULL;
        goto failed;
    }

    for (i = 0u; i < p->module_count; ++i) {
        int canonical_present = 0, tls_present = 0;
        p->modules[i].canonical_file = (uint8_t *)win_state_get_blob(&cursor, p->modules[i].canonical_file_size, &canonical_present);
        p->modules[i].tls.template_data = (uint8_t *)win_state_get_blob(&cursor, p->modules[i].tls.data_size, &tls_present);
        if ((p->modules[i].canonical_file_size && !canonical_present) || (p->modules[i].tls.data_size && !tls_present)) goto failed;
    }
    p->main_tls.template_data = (uint8_t *)win_state_get_blob(&cursor, p->main_tls.data_size, NULL);
    for (i = 0u; i < p->registry.value_count; ++i) {
        int present = 0;
        p->registry.values[i].data = (uint8_t *)win_state_get_blob(&cursor, p->registry.values[i].size, &present);
        if (p->registry.values[i].size && !present) goto failed;
    }
    p->clipboard_text = (uint8_t *)win_state_get_blob(&cursor, p->clipboard_size, NULL);
    p->stdin_ahead = (uint8_t *)win_state_get_blob(&cursor, p->stdin_ahead_size, NULL);
    p->stdin_ahead_capacity = p->stdin_ahead ? p->stdin_ahead_size : 0u;
    if (p->stdin_ahead_next > p->stdin_ahead_size) cursor.failed = 1;
    uint32_t unwritten = 0u, aliases = 0u;
    for (i = 0u; i < WIN_MAX_CRT_FDS; ++i) {
        win_crt_file_state *file = &p->crt_file_state[i];
        aliases += file->alias != 0u;
        if (file->alias > WIN_MAX_CRT_FDS || (file->alias && p->crt_file_state[file->alias - 1u].alias)) cursor.failed = 1;
        int present = 0;
        if (file->out_used) {
            ++unwritten;
            file->out = (uint8_t *)win_state_get_blob(&cursor, file->out_used, &present);
            file->out_capacity = file->out_used;
            if (!present) goto failed;
        }
        if (file->large_capacity) {
            file->large = (uint8_t *)win_state_get_blob(&cursor, file->large_capacity, &present);
            if (!present) goto failed;
        }
        if (file->next > file->count || file->count > (file->large ? file->large_capacity : sizeof(file->input))) goto failed;
    }
    if (unwritten != p->crt_out_pending || aliases != p->crt_aliases) cursor.failed = 1;

    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *h = &p->handles[i];
        int used = xxemul_state_get_u8(&cursor);
        int has_io, module_file;
        if (!used) {
            if (h->in_use) goto failed;
            continue;
        }
        if (!h->in_use) goto failed;
        if (used > 1) goto failed;
        has_io = xxemul_state_get_u8(&cursor);
        module_file = xxemul_state_get_u8(&cursor);
        if (has_io > 1 || module_file > 1) goto failed;
        if (has_io && module_file) {
            uint64_t stored_size = win_state_next_blob_size(&cursor), position;
            h->module_file_data = (uint8_t *)win_state_get_blob(&cursor, UINT64_MAX, NULL);
            position = xxemul_state_get_u64(&cursor);
            if (cursor.failed || stored_size > SIZE_MAX || position > INT64_MAX) goto failed;
            h->io = win_module_file_device(h->module_file_data, (size_t)stored_size);
            if (!h->io) goto no_memory;
            if (xx_io_seek64(h->io, (int64_t)position, SEEK_SET) != 0) goto failed;
        } else if (has_io) {
            uint64_t stored_size = xxemul_state_get_u64(&cursor), position = xxemul_state_get_u64(&cursor);
            int64_t actual_size, actual_position;
            if (!win_state_get_raw(&cursor, saved_digest, sizeof(saved_digest)) || !h->file_path[0] || stored_size > INT64_MAX || position > INT64_MAX) goto failed;
            h->io = xxemul_host_file_open(h->file_path, (h->file_access & (0x40000000u | 0x100u)) ? "r+b" : "rb");
            if (!h->io) {
                xxemul_state_message(error, error_size, "Cannot reopen the Windows host file '%s'", h->file_path);
                status = XXEMUL_STATUS_IO_ERROR;
                problem = NULL;
                goto failed;
            }
            if (!win_state_sha_device(h->io, digest, &actual_size, &actual_position) || actual_size != (int64_t)stored_size ||
                memcmp(saved_digest, digest, sizeof(digest)) != 0) {
                xxemul_state_message(error, error_size, "The Windows host file '%s' is missing, unreadable, or changed since the checkpoint", h->file_path);
                status = XXEMUL_STATUS_IO_ERROR;
                problem = NULL;
                goto failed;
            }
            if (xx_io_seek64(h->io, (int64_t)position, SEEK_SET) != 0) goto failed;
        } else if (module_file) goto failed;
        h->find = win_state_load_find(&cursor);
        if (xxemul_state_get_u8(&cursor)) {
            h->snapshot = (win_toolhelp_snapshot *)malloc(sizeof(*h->snapshot));
            if (!h->snapshot || !win_state_get_raw(&cursor, h->snapshot, sizeof(*h->snapshot))) goto failed;
        }
        h->mapping_data = (uint8_t *)win_state_get_blob(&cursor, h->mapping_size, NULL);
        if (cursor.failed) goto failed;
    }
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_mapped_view *view = &p->mapping_views[i];
        uint32_t slot;
        if (!view->active) continue;
        if (view->active > 1u || view->page_count > WIN_STATE_BLOB_LIMIT / sizeof(*view->pages)) goto failed;
        slot = xxemul_state_get_u32(&cursor);
        if (cursor.failed || slot >= WIN_MAX_HANDLES || !p->handles[slot].in_use || p->handles[slot].kind != WIN_HANDLE_MAPPING) goto failed;
        view->mapping = &p->handles[slot];
        view->pages = (xxemul_windows_page *)win_state_get_blob(&cursor, (uint64_t)view->page_count * sizeof(*view->pages), NULL);
        if (view->page_count && !view->pages) goto failed;
    }
    if (xxemul_state_get_u64(&cursor) != p->allocation_count) goto failed;
    {
        size_t blocks = p->allocation_count / WIN_ALLOCATION_BLOCK_SIZE + (p->allocation_count % WIN_ALLOCATION_BLOCK_SIZE != 0u);
        if (blocks > WIN_STATE_BLOB_LIMIT / sizeof(**p->allocation_blocks) || blocks > SIZE_MAX / sizeof(*p->allocation_blocks)) goto failed;
        p->allocation_blocks = (win_allocation_block **)calloc(blocks ? blocks : 1u, sizeof(*p->allocation_blocks));
        if (!p->allocation_blocks) goto no_memory;
        for (i = 0u; i < blocks; ++i) {
            p->allocation_blocks[i] = (win_allocation_block *)malloc(sizeof(*p->allocation_blocks[i]));
            if (!p->allocation_blocks[i] || !win_state_get_raw(&cursor, p->allocation_blocks[i], sizeof(*p->allocation_blocks[i]))) goto failed;
        }
        p->allocation_block_capacity = blocks * WIN_ALLOCATION_BLOCK_SIZE;
    }
    if (p->error_info_count) {
        p->error_infos = (win_error_info *)malloc(p->error_info_count * sizeof(*p->error_infos));
        if (!p->error_infos || !win_state_get_raw(&cursor, p->error_infos, p->error_info_count * sizeof(*p->error_infos))) goto failed;
        p->error_info_capacity = p->error_info_count;
    }
    if (p->memory_page_count) {
        p->memory_pages = (win_memory_page *)malloc(p->memory_page_count * sizeof(*p->memory_pages));
        if (!p->memory_pages || !win_state_get_raw(&cursor, p->memory_pages, p->memory_page_count * sizeof(*p->memory_pages))) goto failed;
    }
    if (p->sparse_count) {
        p->sparse = (win_sparse *)calloc(p->sparse_count, sizeof(*p->sparse));
        if (!p->sparse) goto no_memory;
    }
    p->sparse_capacity = p->sparse_count;
    for (i = 0u; i < p->sparse_count; ++i) {
        win_sparse *s = &p->sparse[i];
        size_t pages, chunks;
        if (!win_state_get_raw(&cursor, s, sizeof(*s))) goto failed;
        s->pages = NULL;
        s->chunks = NULL;
        s->flat = NULL;
        if (!s->size || s->size > WIN_SPARSE_MAX_RESERVED || s->size > WIN_SPARSE_MAX_RESERVED - sparse_total ||
            (s->size & (WIN_SPARSE_CHUNK - 1u)) != 0u || s->base > UINT64_MAX - s->size) goto failed;
        sparse_total += s->size;
        pages = (size_t)(s->size / 4096u);
        chunks = (size_t)(s->size / WIN_SPARSE_CHUNK);
        s->pages = (uint16_t *)malloc(pages * sizeof(*s->pages));
        s->chunks = (uint8_t **)calloc(chunks, sizeof(*s->chunks));
        if (!s->pages || !s->chunks || !win_state_get_raw(&cursor, s->pages, pages * sizeof(*s->pages))) goto failed;
        if (xxemul_state_get_u8(&cursor)) {
            s->flat = (uint8_t *)win_state_get_blob(&cursor, s->size, NULL);
            if (!s->flat) goto failed;
            for (j = 0u; j < chunks; ++j) s->chunks[j] = s->flat + j * (size_t)WIN_SPARSE_CHUNK;
        } else for (j = 0u; j < chunks; ++j) if (xxemul_state_get_u8(&cursor)) {
            s->chunks[j] = (uint8_t *)malloc((size_t)WIN_SPARSE_CHUNK);
            if (!s->chunks[j] || !win_state_get_raw(&cursor, s->chunks[j], (size_t)WIN_SPARSE_CHUNK)) goto failed;
        }
    }
    if (sparse_total != p->sparse_reserved) goto failed;
    if (p->critical_section_count) {
        p->critical_sections = (win_critical_section *)malloc(p->critical_section_count * sizeof(*p->critical_sections));
        if (!p->critical_sections || !win_state_get_raw(&cursor, p->critical_sections, p->critical_section_count * sizeof(*p->critical_sections))) goto failed;
        p->critical_section_capacity = p->critical_section_count;
    }
    if (p->com_proxy_count) {
        p->com_proxy_ids = (win_com_proxy_id *)malloc(p->com_proxy_count * sizeof(*p->com_proxy_ids));
        if (!p->com_proxy_ids || !win_state_get_raw(&cursor, p->com_proxy_ids, p->com_proxy_count * sizeof(*p->com_proxy_ids))) goto failed;
        p->com_proxy_capacity = p->com_proxy_count;
    }
    if (p->com_class_count) {
        p->com_classes = (win_com_class *)malloc(p->com_class_count * sizeof(*p->com_classes));
        if (!p->com_classes || !win_state_get_raw(&cursor, p->com_classes, p->com_class_count * sizeof(*p->com_classes))) goto failed;
        p->com_class_capacity = p->com_class_count;
    }
    if (xxemul_state_get_u32(&cursor)) {
        size_t bytes = ((size_t)UINT16_MAX + 1u) * sizeof(*p->multimedia_period_requests);
        p->multimedia_period_requests = (uint32_t *)malloc(bytes);
        if (!p->multimedia_period_requests || !win_state_get_raw(&cursor, p->multimedia_period_requests, bytes)) goto failed;
    }
    p->device_pixels = (uint32_t *)win_state_get_blob(&cursor, (uint64_t)p->device_pixel_capacity * sizeof(*p->device_pixels), NULL);
    if (xxemul_state_get_u8(&cursor)) {
        p->registered_messages = (win_registered_message_registry *)calloc(1u, sizeof(*p->registered_messages));
        if (!p->registered_messages) goto no_memory;
        p->registered_messages->count = xxemul_state_get_u32(&cursor);
        if (p->registered_messages->count > WIN_REGISTERED_MESSAGES ||
            !win_state_get_raw(&cursor, p->registered_messages->buckets, sizeof(p->registered_messages->buckets))) goto failed;
        for (i = 0u; i < p->registered_messages->count; ++i) {
            if (!win_state_get_raw(&cursor, &p->registered_messages->entries[i], sizeof(*p->registered_messages->entries))) goto failed;
            p->registered_messages->entries[i].name = win_state_get_wide(&cursor, 32768u);
        }
    }
    if (xxemul_state_get_u8(&cursor)) {
        p->global_atoms = (win_global_atoms *)calloc(1u, sizeof(*p->global_atoms));
        if (!p->global_atoms) goto no_memory;
        p->global_atoms->count = xxemul_state_get_u32(&cursor);
        p->global_atoms->free_head = xxemul_state_get_u16(&cursor);
        if (p->global_atoms->count > 0x4000u || !win_state_get_raw(&cursor, p->global_atoms->buckets, sizeof(p->global_atoms->buckets))) goto failed;
        for (i = 0u; i < p->global_atoms->count; ++i) {
            if (!win_state_get_raw(&cursor, &p->global_atoms->entries[i], sizeof(*p->global_atoms->entries))) goto failed;
            p->global_atoms->entries[i].name = win_state_get_wide(&cursor, 32768u);
        }
    }
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) if (!win_state_load_gui_object(&cursor, &p->gui_objects[i])) goto failed;
    for (i = 0u; i < WIN_MAX_THREADS; ++i) if (xxemul_state_get_u8(&cursor)) {
        win_file_picker *picker = (win_file_picker *)calloc(1u, sizeof(*picker));
        p->message_boxes[i].picker = picker;
        if (!picker || !win_state_get_raw(&cursor, picker, sizeof(*picker))) goto failed;
        picker->note = NULL;
        picker->list.records = NULL;
        if (picker->list.count > WIN_STATE_BLOB_LIMIT / WIN_STATE_FIND_RECORD) goto failed;
        picker->list.records = (win_find_record *)win_state_get_blob(&cursor, (uint64_t)picker->list.count * WIN_STATE_FIND_RECORD, NULL);
        picker->list.capacity = picker->list.count;
    }
    for (i = 0u; i < WIN_SETUP_INF_FILES; ++i) p->setup_inf[i] = win_state_load_inf(&cursor, 0u);
    for (i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i) if (xxemul_state_get_u8(&cursor)) {
        win_setup_file_queue *queue = (win_setup_file_queue *)calloc(1u, sizeof(*queue));
        uint64_t count;
        p->setup_queues[i] = queue;
        if (!queue) goto no_memory;
        count = xxemul_state_get_u64(&cursor);
        queue->handle = xxemul_state_get_u32(&cursor);
        queue->committing = (int)xxemul_state_get_u32(&cursor);
        if (cursor.failed || count > WIN_SETUP_QUEUE_LIMIT) goto failed;
        queue->copies = (win_setup_queue_copy *)calloc(count ? (size_t)count : 1u, sizeof(*queue->copies));
        if (!queue->copies) goto no_memory;
        queue->capacity = queue->count = (size_t)count;
        for (j = 0u; j < queue->count; ++j) {
            queue->copies[j].source = xxemul_state_get_string(&cursor, 32768u, NULL);
            queue->copies[j].target = xxemul_state_get_string(&cursor, 32768u, NULL);
            queue->copies[j].style = xxemul_state_get_u32(&cursor);
        }
    }
    if (xxemul_state_get_u8(&cursor)) {
        p->actctx = (win_actctx_state *)malloc(sizeof(*p->actctx));
        if (!p->actctx || !win_state_get_raw(&cursor, p->actctx, sizeof(*p->actctx))) goto failed;
    }
    for (i = 0u; i < sizeof(p->actctx_created) / sizeof(p->actctx_created[0]); ++i) if (xxemul_state_get_u8(&cursor)) {
        p->actctx_created[i] = (win_actctx_state *)malloc(sizeof(*p->actctx_created[i]));
        if (!p->actctx_created[i] || !win_state_get_raw(&cursor, p->actctx_created[i], sizeof(*p->actctx_created[i]))) goto failed;
    }
    {
        uint32_t count = xxemul_state_get_u32(&cursor);
        win_shell_link **next = &p->shell_links;
        if (count > WIN_LINK_LIMIT) goto failed;
        for (i = 0u; i < count; ++i) {
            *next = (win_shell_link *)calloc(1u, sizeof(**next));
            if (!*next || !win_state_get_raw(&cursor, *next, sizeof(**next))) goto failed;
            (*next)->next = NULL;
            next = &(*next)->next;
        }
    }
    if (xxemul_state_get_u8(&cursor)) {
        p->fdi = (struct win_fdi_state *)calloc(1u, sizeof(*p->fdi));
        if (!p->fdi || !win_state_get_raw(&cursor, p->fdi->contexts, sizeof(p->fdi->contexts)) || xxemul_state_get_u32(&cursor) != 0u) goto failed;
    }
    if (xxemul_state_get_u8(&cursor)) {
        p->scratch = (win_scratch *)calloc(1u, sizeof(*p->scratch));
        if (!p->scratch || !win_state_get_raw(&cursor, p->scratch, sizeof(*p->scratch))) goto failed;
        p->scratch->entries = NULL;
        if (p->scratch->entry_count > WIN_SCRATCH_DEFAULT_OPERATIONS) goto failed;
        p->scratch->entries = (win_scratch_entry *)calloc(p->scratch->entry_count ? p->scratch->entry_count : 1u, sizeof(*p->scratch->entries));
        if (!p->scratch->entries) goto no_memory;
        p->scratch->entry_capacity = p->scratch->entry_count;
        for (i = 0u; i < p->scratch->entry_count; ++i) {
            if (!win_state_get_raw(&cursor, &p->scratch->entries[i], sizeof(*p->scratch->entries))) goto failed;
            p->scratch->entries[i].path = p->scratch->entries[i].related_path = NULL;
            p->scratch->entries[i].path = xxemul_state_get_string(&cursor, 32768u, NULL);
            p->scratch->entries[i].related_path = xxemul_state_get_string(&cursor, 32768u, NULL);
        }
    }
    if (xxemul_state_get_u8(&cursor)) {
        int present = 0;
        char *path = xxemul_state_get_string(&cursor, 32768u, &present);
        if (!present) goto failed;
#if defined(_WIN32)
        free(path);
        goto failed;
#else
        if (live && live->registry_file && !strcmp(live->registry_file->path, path)) {
            p->registry_file = live->registry_file;
            prepared->registry_file_reused = 1;
        } else {
            win_registry temporary;
            memset(&temporary, 0, sizeof(temporary));
            status = win_registry_file_open(path, &temporary, &p->registry_file, p->scratch != NULL);
            for (i = 0u; i < temporary.value_count; ++i) free(temporary.values[i].data);
            if (status != XXEMUL_STATUS_OK) {
                free(path);
                problem = "Cannot reopen the registry file belonging to the Windows state";
                goto failed;
            }
        }
        free(path);
#endif
    }
    if (live && !win_state_copy_roots(p, live)) goto no_memory;
    {
        unsigned owner = xxemul_state_get_u8(&cursor);
        if (cursor.failed || owner > 1u) goto failed;
        if (owner) {
            if (shared_tree || !p->tree_owner) goto failed;
            p->process_tree = (win_process_tree *)calloc(1u, sizeof(*p->process_tree));
            if (!p->process_tree) goto no_memory;
            if (!win_state_get_raw(&cursor, p->process_tree, sizeof(*p->process_tree)) || p->process_tree->root ||
                !p->process_tree->processes || p->process_tree->processes > 8u || p->process_tree->memory > UINT64_C(0x10000000)) goto failed;
            p->process_tree->root = p;
            for (size_t pipe = 0u; pipe < WIN_MAX_PIPES; ++pipe) p->process_tree->pipes[pipe].extra = NULL;
        } else {
            if (p->tree_owner) goto failed;
            p->process_tree = shared_tree;
        }
        for (i = 0u; i < WIN_MAX_CHILDREN; ++i) {
            if (p->children[i].active && !p->process_tree) goto failed;
            status = win_state_load_child(&cursor, p, i, error, error_size);
            if (status != XXEMUL_STATUS_OK) {
                problem = status == XXEMUL_STATUS_OUT_OF_MEMORY ? "Out of memory while loading a Windows child process" : NULL;
                goto failed;
            }
        }
        if (owner) {
            uint32_t processes = 0u;
            uint64_t memory = 0u;
            if (!win_state_measure_tree(p, emulator, &processes, &memory) ||
                processes != p->process_tree->processes || memory != p->process_tree->memory || !win_pipe_validate_tree(p)) goto failed;
        }
    }
    if (cursor.failed || cursor.offset != cursor.size) goto failed;
    *result = prepared;
    return XXEMUL_STATUS_OK;
no_memory:
    status = XXEMUL_STATUS_OUT_OF_MEMORY;
    problem = "Out of memory while loading the Windows process";
failed:
    if (problem) xxemul_state_message(error, error_size, "%s", problem);
    xxemul_windows_state_discard(prepared);
    return status;
}

xxemul_status xxemul_windows_state_prepare(xxemul *emulator, const uint8_t *data, size_t size, void **result,
                                           char *error, size_t error_size)
{
    return win_state_prepare_tree(emulator, data, size, result, error, error_size, NULL, 0u);
}

static void win_state_rebind_math(xxemul_windows *process, const xxemul_windows *live)
{
    for (size_t i = 0u; i < WIN_MAX_APIS; ++i) {
        if (!strcmp(process->apis[i].qualified, live->apis[i].qualified) && !strcmp(process->apis[i].module, live->apis[i].module))
            process->apis[i].math = live->apis[i].math;
    }
    process->device_enabled = live->device_enabled;
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) if (process->children[i].active && process->children[i].emulator)
        win_state_rebind_math(process->children[i].emulator->windows, live);
}

static void win_state_rebind_children(xxemul_windows *process)
{
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) if (process->children[i].active && process->children[i].emulator) {
        xxemul *child = process->children[i].emulator;
        child->stream_output = win_child_output;
        child->stream_output_context = process;
        child->console_file = process->emulator->console_file;
        child->console_file_context = process->emulator->console_file_context;
        child->windows->emulator = child;
        child->windows->process_tree = process->process_tree;
        win_state_rebind_children(child->windows);
    }
}

void xxemul_windows_state_commit(xxemul *emulator, void *opaque)
{
    win_state_prepared *prepared = (win_state_prepared *)opaque;
    xxemul_windows *replacement = prepared->process;
    xxemul_windows *live = emulator->windows;
    xxemul_windows *installed;
    replacement->emulator = emulator;
    if (live) {
        win_state_rebind_math(replacement, live);
        if (prepared->registry_file_reused) live->registry_file = NULL;
        win_state_release(live, 0);
        memcpy(live, replacement, sizeof(*live));
        win_release_process(replacement);
        installed = live;
    } else {
        emulator->windows = replacement;
        installed = replacement;
    }
    installed->emulator = emulator;
    if (installed->tree_owner && installed->process_tree) installed->process_tree->root = installed;
    win_state_rebind_children(installed);
    free(prepared);
}
