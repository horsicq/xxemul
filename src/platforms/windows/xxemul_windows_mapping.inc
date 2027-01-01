/* Bounded process-local file sections. Included after the handle primitives.
 * Each live view owns its allocation, saved pages and mapping reference.
 * Views share each page until its first copy-on-write store. */
static int win_mapping_related(const win_handle *first, const win_handle *second)
{
    return first == second || (*first->file_path && !strcmp(first->file_path, second->file_path));
}

/* Commit bytes to every related section, then to every shared overlapping
 * view. Both view addresses and section offsets are page-aligned, so a
 * single-page source span also fits one destination page. */
static void win_mapping_publish(xxemul_windows *process, win_mapped_view *source,
                                uint64_t offset, const uint8_t *bytes, size_t count)
{
    size_t index;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_handle *mapping = &process->handles[index];
        uint64_t start, end, destination;
        if (!mapping->in_use || mapping->kind != WIN_HANDLE_MAPPING || !mapping->mapping_data ||
            !win_mapping_related(source->mapping, mapping)) continue;
        if (offset >= mapping->mapping_size || source->offset >= mapping->mapping_size) continue;
        start = offset > source->offset ? offset : source->offset;
        end = offset + count < source->offset + source->size ? offset + count : source->offset + source->size;
        destination = start;
        if (start < end && destination < mapping->mapping_size) {
            size_t available = (size_t)(end - start);
            if (available > mapping->mapping_size - destination) available = (size_t)(mapping->mapping_size - destination);
            memcpy(mapping->mapping_data + destination, bytes + (start - offset), available);
        }
    }
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_mapped_view *view = &process->mapping_views[index];
        uint64_t start, end, destination;
        size_t available;
        if (!view->active || view == source ||
            !win_mapping_related(source->mapping, view->mapping)) continue;
        start = offset > view->offset ? offset : view->offset;
        end = offset + count < view->offset + view->size ? offset + count : view->offset + view->size;
        if (start >= end) continue;
        destination = start - view->offset;
        available = (size_t)(end - start);
        if (view->address >= process->emulator->region_address &&
            view->address - process->emulator->region_address <= process->emulator->region_size &&
            destination <= process->emulator->region_size - (view->address - process->emulator->region_address) &&
            available <= process->emulator->region_size - (view->address - process->emulator->region_address) - destination) {
            size_t at = (size_t)(view->address - process->emulator->region_address + destination);
            if (!process->memory_pages[at / 4096u].copied)
                memcpy(process->emulator->region_data + at, bytes + (start - offset), available);
        }
    }
}

void xxemul_windows_mapping_write(xxemul_windows *process, uint64_t address, const void *buffer, size_t size)
{
    size_t index;
    if (!process || !process->mapping_view_count || !buffer) return;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_mapped_view *view = &process->mapping_views[index];
        uint64_t start, end;
        if (!view->active) continue;
        start = address > view->address ? address : view->address;
        end = address + size < view->address + view->size ? address + size : view->address + view->size;
        while (start < end) {
            size_t at = (size_t)(start - process->emulator->region_address);
            win_memory_page *page = &process->memory_pages[at / 4096u];
            size_t count = 4096u - (at % 4096u);
            if (count > end - start) count = (size_t)(end - start);
            /* Host writes bypass guest permission checks. They still
             * make a copy, just like an instruction in the guest. */
            if (page->protect & 0x88u)
                (void)win_memory_flat_access(process, start, count, 1u, 0);
            if ((view->access & 2u) && !page->copied)
                win_mapping_publish(process, view, view->offset + (start - view->address),
                                    (const uint8_t *)buffer + (start - address), count);
            start += count;
        }
    }
}

static int win_mapping_host_restore(win_handle *mapping, uint64_t offset, const uint8_t *bytes, size_t count)
{
    return xx_io_seek64(mapping->io, (int64_t)offset, SEEK_SET) == 0 &&
           xx_io_write(mapping->io, bytes, count) == (int64_t)count &&
           xx_io_seek64(mapping->io, 0, SEEK_CUR) == 0 && xx_io_file_flush(mapping->io);
}

static int win_mapping_flush(xxemul_windows *process, win_mapped_view *view, uint64_t address, uint64_t length)
{
    win_handle *mapping = view->mapping;
    uint64_t offset, count;
    const uint8_t *bytes;
    if (address < view->address || address - view->address >= view->size) { process->last_error = 487u; return 0; }
    offset = view->offset + (address - view->address);
    count = length ? length : view->size - (address - view->address);
    if (count > view->size - (address - view->address)) { process->last_error = 87u; return 0; }
    if (!(view->access & 2u) || (view->access & 1u)) return 1;
    if (address < process->emulator->region_address || address - process->emulator->region_address > process->emulator->region_size ||
        count > process->emulator->region_size - (address - process->emulator->region_address)) {
        process->last_error = 487u;
        return 0;
    }
    /* A writable view can now contain private pages. Flush the shared
     * section, never the private bytes that replaced them in this view. */
    bytes = mapping->mapping_data + offset;
    /* The shared section cache already reflects guest writes. Compare against
     * the backing file to avoid charging unchanged views to the journal. */
    uint8_t *saved = NULL;
    if (mapping->io && *mapping->file_path && win_scratch_at(process)) {
        saved = (uint8_t *)malloc((size_t)count);
        if (!saved) { process->last_error = 8u; return 0; }
        if (!xx_io_read_at(mapping->io, (int64_t)offset, saved, (size_t)count)) {
            free(saved);
            win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
            process->last_error = 30u;
            return 0;
        }
        if (!memcmp(saved, bytes, (size_t)count)) {
            free(saved);
            return 1;
        }
        if (!win_scratch_prepare(process)) { free(saved); return 0; }
    }
    if (mapping->io && (xx_io_seek64(mapping->io, (int64_t)offset, SEEK_SET) != 0 ||
                        xx_io_write(mapping->io, bytes, (size_t)count) != (int64_t)count ||
                        xx_io_seek64(mapping->io, 0, SEEK_CUR) != 0 || !xx_io_file_flush(mapping->io))) {
        (void)win_mapping_host_restore(mapping, offset, saved ? saved : mapping->mapping_data + offset, (size_t)count);
        free(saved);
        if (*mapping->file_path) win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        process->last_error = 29u;
        return 0;
    }
    if (mapping->io && *mapping->file_path && !win_scratch_record(process, mapping->file_path, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL)) {
        (void)win_mapping_host_restore(mapping, offset, saved ? saved : mapping->mapping_data + offset, (size_t)count);
        free(saved);
        process->last_error = 112u;
        return 0;
    }
    free(saved);
    return 1;
}

static uint64_t win_mapping_create(xxemul_windows *process, const char *api_name, const uint64_t *arg)
{
    enum { section_commit = 0x08000000u, section_no_cache = 0x10000000u };
    uint64_t size = ((uint64_t)(uint32_t)arg[3] << 32u) | (uint32_t)arg[4];
    uint32_t protect = (uint32_t)arg[2] & 0xffu;
    uint32_t extra = (uint32_t)arg[2] & ~0xffu;
    uint64_t invalid = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
    win_handle *file = NULL, *entry;
    xx_io_device *backing = NULL;
    uint8_t *data;
    char name[128] = {0};
    size_t slot, index;
    int writable = protect == 4u || protect == 0x40u;
    if (arg[5] && !win_guest_string(process, arg[5], name, sizeof(name), win_suffix(api_name, "W"))) {
        process->last_error = 998u; return 0;
    }
    if (*name) for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_handle *existing = &process->handles[index];
        uint64_t handle;
        size_t alias;
        if (!existing->in_use || existing->kind == WIN_HANDLE_ALIAS || strcmp(existing->name, name)) continue;
        if (existing->kind != WIN_HANDLE_MAPPING) { process->last_error = 6u; return 0; }
        handle = existing->closed ? 0u : 0x100u + index;
        for (alias = 0u; !handle && alias < WIN_MAX_HANDLES; ++alias)
            if (process->handles[alias].in_use && process->handles[alias].kind == WIN_HANDLE_ALIAS &&
                process->handles[alias].root_slot == index) handle = 0x100u + alias;
        handle = handle ? win_duplicate_handle(process, handle, 0) : 0u;
        process->last_error = handle ? 183u : 4u;
        return handle;
    }
    /* Section storage lives in a guest buffer, so bypassing the platform cache needs no additional work. */
    if (extra != 0u && extra != section_commit && extra != section_no_cache && extra != (section_commit | section_no_cache)) {
        process->last_error = 50u;
        return 0;
    }
    if (protect != 2u && protect != 4u && protect != 8u && protect != 0x20u && protect != 0x40u && protect != 0x80u) {
        process->last_error = 87u; return 0;
    }
    if (arg[0] != invalid) {
        int64_t file_size;
        file = win_handle_at(process, arg[0]);
        if (!file || file->kind != WIN_HANDLE_FILE || !file->io || !*file->file_path) { process->last_error = 6u; return 0; }
        if (!(file->file_access & (file->module_file_data?0x80000001u:0x80000000u)) || (writable && !(file->file_access & 0x40000000u))) {
            process->last_error = 5u; return 0;
        }
        file_size = xx_io_total_size(file->io);
        if (file_size < 0) { process->last_error = 6u; return 0; }
        if (!size) size = (uint64_t)file_size;
        if (!size) { process->last_error = 1006u; return 0; }
        if (size > (uint64_t)file_size && !writable) { process->last_error = 5u; return 0; }
    } else if (!size) { process->last_error = 87u; return 0; }
    if (size > WIN_MAX_IO) { process->last_error = 8u; return 0; }
    for (slot = 0u; slot < WIN_MAX_HANDLES && process->handles[slot].in_use; ++slot) {}
    if (slot == WIN_MAX_HANDLES) { process->last_error = 4u; return 0; }
    data = (uint8_t *)calloc(1u, (size_t)size);
    if (!data) { process->last_error = 8u; return 0; }
    if(file&&file->module_file_data){
        /* Independent readonly/COW section storage outlives the file handle. */
        if(!xx_io_read_at(file->io,0,data,(size_t)size)){free(data);process->last_error=30u;return 0;}
    }else if (file) {
        int extended = 0;
        backing = xxemul_host_file_open(file->file_path, writable ? "r+b" : "rb");
        if (!backing) { free(data); process->last_error = 5u; return 0; }
        if ((uint64_t)xx_io_total_size(backing) < size) {
            uint64_t before = win_scratch_footprint(process, file->file_path);
            if (!win_scratch_resize_allowed(process, backing, (int64_t)size)) { xx_io_close(backing); free(data); return 0; }
            if (xx_io_resize(backing, (int64_t)size) != 0) {
                win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
                xx_io_close(backing); free(data); process->last_error = 112u; return 0;
            }
            extended = 1;
            if (!win_scratch_record_change(process, file->file_path, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before)) {
                xx_io_close(backing); free(data); process->last_error = 112u; return 0;
            }
        }
        if (!xx_io_read_at(backing, 0, data, (size_t)size)) {
            if (extended) win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
            xx_io_close(backing); free(data); process->last_error = 30u; return 0;
        }
    }
    if (file) {
        /* An independently opened section joins the existing coherent file
         * cache instead of resurrecting stale bytes from the host. */
        for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
            win_handle *other = &process->handles[index];
            if (other->in_use && other->kind == WIN_HANDLE_MAPPING && other->mapping_data &&
                !strcmp(other->file_path, file->file_path)) {
                size_t shared = (size_t)(size < other->mapping_size ? size : other->mapping_size);
                memcpy(data, other->mapping_data, shared);
                break;
            }
        }
    }
    entry = &process->handles[slot];
    memset(entry, 0, sizeof(*entry));
    entry->kind = WIN_HANDLE_MAPPING;
    entry->mapping_size = size;
    entry->mapping_protect = protect;
    entry->mapping_data = data;
    entry->io = backing;
    entry->references = 1u;
    entry->root_slot = (uint16_t)slot;
    entry->in_use = 1u;
    (void)win_copy(entry->name, sizeof(entry->name), name);
    if (file) (void)win_copy(entry->file_path, sizeof(entry->file_path), file->file_path);
    process->last_error = 0u;
    return 0x100u + slot;
}

static uint32_t win_mapping_page_protect(const win_handle *entry, uint32_t access)
{
    int execute = entry->mapping_protect >= 0x20u && (access & 0x20u) != 0u;
    if (access & 1u) return execute ? 0x80u : 0x08u; /* PAGE_[EXECUTE_]WRITECOPY */
    if (access & 2u) return execute ? 0x40u : 0x04u; /* PAGE_[EXECUTE_]READWRITE */
    if (access & 4u) return execute ? 0x20u : 0x02u; /* PAGE_[EXECUTE_]READ */
    return 0u;
}

static void win_mapping_view_discard(xxemul_windows *process, win_mapped_view *view)
{
    win_allocation *record = win_find_allocation(process, view->allocation);
    uint64_t reference = view->reference;
    if (record) win_allocation_release(process, record);
    free(view->pages);
    if (view->active) --process->mapping_view_count;
    memset(view, 0, sizeof(*view));
    if (reference) (void)win_close_handle(process, reference);
}

static uint64_t win_mapping_view(xxemul_windows *process, const char *api_name, const uint64_t *arg)
{
    win_handle *entry = win_handle_at(process, arg[0]);
    uint64_t offset = ((uint64_t)(uint32_t)arg[2] << 32u) | (uint32_t)arg[3];
    uint64_t count = arg[4], allocation, address;
    uint32_t access = (uint32_t)arg[1], protect;
    size_t index, first, last, page_count, slot;
    win_mapped_view *view = NULL;
    if (!entry || entry->kind != WIN_HANDLE_MAPPING) { process->last_error = 6u; return 0; }
    if (strcmp(api_name, "MapViewOfFileEx") == 0 && arg[5]) { process->last_error = 50u; return 0; }
    if (access == 0xf001fu) access = 2u;
    if (!(access & 7u) || (access & ~0x27u) || ((access & 1u) && (access & 2u))) { process->last_error = 87u; return 0; }
    if (((access & 2u) && entry->mapping_protect != 4u && entry->mapping_protect != 0x40u) ||
        ((access & 0x20u) && entry->mapping_protect < 0x20u)) { process->last_error = 5u; return 0; }
    if (offset & 0xffffu) { process->last_error = 1132u; return 0; }
    if (offset >= entry->mapping_size) { process->last_error = 87u; return 0; }
    if (!count) count = entry->mapping_size - offset;
    if (count > entry->mapping_size - offset) { process->last_error = 87u; return 0; }
    protect = win_mapping_page_protect(entry, access);
    if (!protect) { process->last_error = 87u; return 0; }
    if (process->mapping_view_count >= WIN_MAX_HANDLES) { process->last_error = 4u; return 0; }
    for (slot = 0u; slot < WIN_MAX_HANDLES; ++slot) if (!process->mapping_views[slot].active) {
        view = &process->mapping_views[slot];
        break;
    }
    if (!view) { process->last_error = 4u; return 0; }
    view->mapping = entry;
    view->reference = win_duplicate_handle(process, arg[0], 0);
    if (!view->reference) { memset(view, 0, sizeof(*view)); process->last_error = 4u; return 0; }
    allocation = win_heap_alloc(process, ((count + 4095u) & ~UINT64_C(4095)) + 0xffffu);
    if (!allocation) { win_mapping_view_discard(process, view); process->last_error = 8u; return 0; }
    address = (allocation + 0xffffu) & ~UINT64_C(0xffff);
    view->allocation = allocation;
    view->address = address;
    view->size = count;
    view->offset = offset;
    view->access = access;
    if (!win_memory_flat_span(process, address, count) || !process->memory_pages) {
        win_mapping_view_discard(process, view);
        process->last_error = 50u;
        return 0;
    }
    first = (size_t)((address - process->emulator->region_address) / 4096u);
    last = (size_t)((address - process->emulator->region_address + count - 1u) / 4096u);
    page_count = last - first + 1u;
    view->pages = (xxemul_windows_page *)malloc(page_count * sizeof(*view->pages));
    if (!view->pages) {
        win_mapping_view_discard(process, view);
        process->last_error = 8u;
        return 0;
    }
    view->page_count = page_count;
    memcpy(view->pages, process->memory_pages + first, page_count * sizeof(*view->pages));
    /* mapping_data is the live section cache; never reread stale host bytes. */
    if (!win_write(process, address, entry->mapping_data + offset, (size_t)count)) {
        win_mapping_view_discard(process, view);
        process->last_error = 998u;
        return 0;
    }
    for (index = first; index <= last; ++index) {
        process->memory_pages[index].allocation = address;
        process->memory_pages[index].initial_protect = (uint16_t)protect;
        process->memory_pages[index].copied = 0u;
        process->memory_pages[index].protect = protect;
        process->memory_pages[index].state = 0x1000u; /* MEM_COMMIT */
        process->memory_pages[index].type = 0x40000u; /* MEM_MAPPED */
    }
    view->active = 1u;
    ++process->mapping_view_count;
    process->last_error = 0u;
    return address;
}

static int win_mapping_release(xxemul_windows *process, uint64_t address, uint64_t length, int unmap)
{
    size_t index;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_mapped_view *view = &process->mapping_views[index];
        size_t first, page;
        if (!view->active || address < view->address || address - view->address >= view->size) continue;
        if (unmap && address != view->address) break;
        if (!win_mapping_flush(process, view, address, length)) return 0;
        if (unmap) {
            first = (size_t)((view->address - process->emulator->region_address) / 4096u);
            for (page = 0u; page < view->page_count; ++page)
                process->memory_pages[first + page] = view->pages[page];
            win_mapping_view_discard(process, view);
        }
        return 1;
    }
    process->last_error = 487u;
    return 0;
}

static void win_mapping_cleanup(xxemul_windows *process, int flush)
{
    size_t index;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_mapped_view *view = &process->mapping_views[index];
        if (!view->active) continue;
        if (flush && !win_mapping_flush(process, view, view->address, 0u))
            win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        win_mapping_view_discard(process, view);
    }
}
