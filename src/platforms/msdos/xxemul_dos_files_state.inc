/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Save-state of the MS-DOS process session. Included by xxemul_dos_files.c.
 *
 * "DOSS" payload (little-endian):
 *   u32   size of the fixed dos_session prefix
 *   raw   dos_session with every pointer zeroed (drives with roots, current
 *         directories and image paths, PSP call records, FCB tokens and paths,
 *         the EXEC parent stack with its CPU states, floppy paths, counters)
 *   u32   open-file count, then per open file ("open description", shared by
 *         every handle duplicated or inherited from it):
 *           u8 kind (1 host file, 2 file inside a mounted FAT image, 3 NUL/PRN
 *           device), u8 drive, u8 access, u64 position, string path
 *   u32   handle-table count (process depth + 1: parents oldest first, then the
 *         running process), each DOS_MAX_HANDLES entries of
 *           u32 open-file index (0xffffffff none), string host path
 *   per FCB file slot: u8 open, u64 position
 *   per handle table: u32 search count, each u32 DTA, u32 records, u32 next
 *         record, 43-byte records
 *   u32   temporary-attribute count, each string path, u16 attributes
 *   optional suspended DPMI records: u32 parent level, u32 byte count, data
 *
 * Host resources are re-attached by path on load: host files are re-opened
 * (never truncated) and positioned, FAT images re-mounted (a live image with the
 * same path and access is kept), floppies re-attached. */

enum { DOS_STATE_HOST_FILE = 1, DOS_STATE_IMAGE_FILE = 2, DOS_STATE_NULL_DEVICE = 3 };
#define DOS_STATE_MAX_DEVICES (DOS_MAX_HANDLES * (DOS_MAX_PROCESS_DEPTH + 1u))

typedef struct dos_state_prepared {
    dos_session *session;
    uint8_t image_reused[DOS_DRIVE_COUNT]; /* the image object is the live session's */
    uint8_t floppy_change[2];              /* attach (or detach) the floppy at commit */
    char live_floppy[2][DOS_MAX_PATH];     /* what the live machine had attached */
} dos_state_prepared;

/* Every pointer of a session and of its parent stack, cleared. */
static void dos_state_clear_pointers(dos_session *session)
{
    unsigned level, index;
    memset(session->suspended, 0, sizeof(session->suspended));
    session->emulator = NULL;
    session->next = NULL;
    session->searches = NULL;
    session->temp_attributes = NULL;
    for (index = 0u; index < DOS_DRIVE_COUNT; ++index) session->drives[index].image = NULL;
    for (index = 0u; index < DOS_MAX_FCB_FILES; ++index) session->fcb_files[index].device = NULL;
    for (index = 0u; index < DOS_MAX_HANDLES; ++index) {
        session->handles[index].device = NULL;
        session->handles[index].host_path = NULL;
    }
    for (level = 0u; level < DOS_MAX_PROCESS_DEPTH; ++level) {
        session->parents[level].searches = NULL;
        for (index = 0u; index < DOS_MAX_HANDLES; ++index) {
            session->parents[level].handles[index].device = NULL;
            session->parents[level].handles[index].host_path = NULL;
        }
    }
}

/* Padding and dead storage of the raw session: parent levels above the process
 * depth hold whatever an earlier EXEC left, and a parent record is assigned
 * from a stack temporary (see XXEMUL_STATE_SCRUB_BEGIN). */
static void dos_state_scrub(dos_session *session)
{
    unsigned level;
    for (level = 0u; level < DOS_MAX_PROCESS_DEPTH; ++level) {
        dos_parent *parent = &session->parents[level];
        if (level >= session->depth) {
            memset(parent, 0, sizeof(*parent));
            continue;
        }
        XXEMUL_STATE_SCRUB_BEGIN(dos_parent, parent)
        XXEMUL_STATE_SCRUB_FIELD(process_psp)
        XXEMUL_STATE_SCRUB_FIELD(state)
        XXEMUL_STATE_SCRUB_FIELD(segments)
        XXEMUL_STATE_SCRUB_FIELD(mode)
        XXEMUL_STATE_SCRUB_FIELD(psp)
        XXEMUL_STATE_SCRUB_FIELD(dta_segment)
        XXEMUL_STATE_SCRUB_FIELD(dta_offset)
        XXEMUL_STATE_SCRUB_FIELD(dta_selector)
        XXEMUL_STATE_SCRUB_FIELD(vectors)
        XXEMUL_STATE_SCRUB_FIELD(handles)
        XXEMUL_STATE_SCRUB_FIELD(searches)
        XXEMUL_STATE_SCRUB_FIELD(input_buffer)
        XXEMUL_STATE_SCRUB_FIELD(input_count)
        XXEMUL_STATE_SCRUB_FIELD(input_pending)
        XXEMUL_STATE_SCRUB_FIELD(flush_pending)
        XXEMUL_STATE_SCRUB_FIELD(flush_function)
        XXEMUL_STATE_SCRUB_FIELD(flush_cs)
        XXEMUL_STATE_SCRUB_FIELD(flush_ip)
        XXEMUL_STATE_SCRUB_FIELD(flush_ds)
        XXEMUL_STATE_SCRUB_FIELD(flush_dx)
        XXEMUL_STATE_SCRUB_FIELD(cr0)
        XXEMUL_STATE_SCRUB_FIELD(gdtr_base)
        XXEMUL_STATE_SCRUB_FIELD(idtr_base)
        XXEMUL_STATE_SCRUB_FIELD(ldtr_base)
        XXEMUL_STATE_SCRUB_FIELD(ldtr_limit)
        XXEMUL_STATE_SCRUB_FIELD(tr_base)
        XXEMUL_STATE_SCRUB_FIELD(tr_limit)
        XXEMUL_STATE_SCRUB_FIELD(gdtr_limit)
        XXEMUL_STATE_SCRUB_FIELD(idtr_limit)
        XXEMUL_STATE_SCRUB_FIELD(ldtr_selector)
        XXEMUL_STATE_SCRUB_FIELD(tr_selector)
        XXEMUL_STATE_SCRUB_FIELD(dpmi_prepared)
        XXEMUL_STATE_SCRUB_END();
        xxemul_state_scrub_x86(&parent->state);
        xxemul_state_scrub_segments(parent->segments, 6u);
    }
}

/* Handle table `table` of a session: parents oldest first, then the running process. */
static dos_handle *dos_state_table(dos_session *session, unsigned table)
{
    return table < session->depth ? session->parents[table].handles : session->handles;
}

static dos_search **dos_state_searches(dos_session *session, unsigned table)
{
    return table < session->depth ? &session->parents[table].searches : &session->searches;
}

int xxemul_dos_files_state_present(xxemul *emulator)
{
    int present;
    dos_lock();
    present = dos_find(emulator) != NULL;
    dos_unlock();
    return present;
}

void xxemul_dos_files_note_floppy(xxemul *emulator, unsigned drive, const char *path)
{
    dos_session *session;
    if (drive >= 2u) return;
    dos_lock();
    session = dos_find(emulator);
    if (session) {
        size_t length = path ? strlen(path) : 0u;
        if (length >= DOS_MAX_PATH) length = 0u;
        if (length) memcpy(session->floppy_path[drive], path, length);
        session->floppy_path[drive][length] = '\0';
    }
    dos_unlock();
}

xxemul_status xxemul_dos_files_state_save(xxemul *emulator, xxemul_state_buffer *out, char *error, size_t error_size)
{
    xx_io_device **devices = NULL;
    dos_session *session, *copy = NULL;
    uint32_t device_count = 0u, index;
    unsigned table, tables, drive;
    xxemul_status status = XXEMUL_STATUS_OK;

    dos_lock();
    session = dos_find(emulator);
    if (!session) {
        dos_unlock();
        xxemul_state_message(error, error_size, "The DOS machine has no process session");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    copy = (dos_session *)malloc(sizeof(*copy));
    devices = (xx_io_device **)calloc(DOS_STATE_MAX_DEVICES, sizeof(*devices));
    if (!copy || !devices) {
        status = XXEMUL_STATUS_OUT_OF_MEMORY;
        goto done;
    }
    memcpy(copy, session, sizeof(*copy));
    dos_state_clear_pointers(copy);
    dos_state_scrub(copy);
    /* A floppy detached behind the session's back has no path to re-attach. */
    for (drive = 0u; drive < 2u; ++drive)
        if (!emulator->dos_floppy[drive]) copy->floppy_path[drive][0] = '\0';
    xxemul_state_put_u32(out, (uint32_t)offsetof(dos_session, suspended));
    xxemul_state_put(out, copy, offsetof(dos_session, suspended));

    /* Open files, one record per open description. */
    tables = session->depth + 1u;
    for (table = 0u; table < tables; ++table) {
        dos_handle *handles = dos_state_table(session, table);
        for (index = 0u; index < DOS_MAX_HANDLES; ++index) {
            uint32_t known = 0u;
            if (!handles[index].device) continue;
            while (known < device_count && devices[known] != handles[index].device) ++known;
            if (known == device_count) devices[device_count++] = handles[index].device;
        }
    }
    xxemul_state_put_u32(out, device_count);
    for (index = 0u; index < device_count; ++index) {
        const dos_handle *owner = NULL;
        int64_t position;
        uint8_t kind;
        for (table = 0u; table < tables && !owner; ++table) {
            dos_handle *handles = dos_state_table(session, table);
            unsigned slot;
            for (slot = 0u; slot < DOS_MAX_HANDLES && !owner; ++slot)
                if (handles[slot].device == devices[index]) owner = &handles[slot];
        }
        kind = owner->device_info ? DOS_STATE_NULL_DEVICE
             : dos_drive_image(session, owner->drive) ? DOS_STATE_IMAGE_FILE : DOS_STATE_HOST_FILE;
        position = kind == DOS_STATE_NULL_DEVICE ? 0 : xx_io_tell(devices[index]);
        if (position < 0 || (kind != DOS_STATE_NULL_DEVICE && !owner->host_path)) {
            xxemul_state_message(error, error_size, "Cannot read the position of an open DOS file");
            status = XXEMUL_STATUS_IO_ERROR;
            goto done;
        }
        xxemul_state_put_u8(out, kind);
        xxemul_state_put_u8(out, owner->drive);
        xxemul_state_put_u8(out, owner->access);
        xxemul_state_put_u64(out, (uint64_t)position);
        xxemul_state_put_string(out, owner->host_path);
    }

    /* Handle tables. */
    xxemul_state_put_u32(out, tables);
    for (table = 0u; table < tables; ++table) {
        dos_handle *handles = dos_state_table(session, table);
        for (index = 0u; index < DOS_MAX_HANDLES; ++index) {
            uint32_t known = UINT32_MAX;
            if (handles[index].device) {
                known = 0u;
                while (devices[known] != handles[index].device) ++known;
            }
            xxemul_state_put_u32(out, known);
            xxemul_state_put_string(out, handles[index].host_path);
        }
    }

    /* FCB files: the path, token and owner depth are in the raw session. */
    for (index = 0u; index < DOS_MAX_FCB_FILES; ++index) {
        xx_io_device *device = session->fcb_files[index].device;
        int64_t position = device ? xx_io_tell(device) : 0;
        if (position < 0) {
            xxemul_state_message(error, error_size, "Cannot read the position of an open DOS FCB file");
            status = XXEMUL_STATUS_IO_ERROR;
            goto done;
        }
        xxemul_state_put_u8(out, device != NULL);
        xxemul_state_put_u64(out, (uint64_t)position);
    }

    /* Directory searches of every process level. */
    for (table = 0u; table < tables; ++table) {
        const dos_search *search;
        uint32_t count = 0u;
        for (search = *dos_state_searches(session, table); search; search = search->next) ++count;
        xxemul_state_put_u32(out, count);
        for (search = *dos_state_searches(session, table); search; search = search->next) {
            xxemul_state_put_u32(out, search->dta);
            xxemul_state_put_u32(out, (uint32_t)search->count);
            xxemul_state_put_u32(out, (uint32_t)search->next_record);
            xxemul_state_put(out, search->records, search->count * sizeof(search->records[0]));
        }
    }

    /* Attributes of temporary files. */
    {
        const dos_temp_attributes *entry;
        uint32_t count = 0u;
        for (entry = session->temp_attributes; entry; entry = entry->next) ++count;
        xxemul_state_put_u32(out, count);
        for (entry = session->temp_attributes; entry; entry = entry->next) {
            xxemul_state_put_string(out, entry->path);
            xxemul_state_put_u16(out, entry->attributes);
        }
    }

    /* Leave ordinary sessions byte compatible with existing DOSS files. */
    for (table = 0; table < session->depth; ++table) {
        const dos_suspended_client *saved = session->suspended[table];
        if (!saved) continue;
        xxemul_state_put_u32(out, table);
        xxemul_state_put_u32(out, saved->bytes);
        xxemul_state_put(out, saved, offsetof(dos_suspended_client, region) + saved->bytes);
    }

done:
    dos_unlock();
    free(devices);
    free(copy);
    if (status == XXEMUL_STATUS_OUT_OF_MEMORY) xxemul_state_message(error, error_size, "Out of memory while saving the DOS session");
    return status;
}

/* Guest directory fields retain their legacy byte representation. */
#define DOS_STATE_TERMINATE(field) ((field)[sizeof(field) - 1u] = '\0')

/* State strings have exact-sized allocations; ACP to UTF-8 can grow them. */
static int dos_state_upgrade_path(char **path)
{
    char upgraded[DOS_MAX_PATH];
    size_t length;
    char *replacement;
    if (!*path) return 1;
    length = strlen(*path);
    if (length >= sizeof(upgraded)) return 0;
    memcpy(upgraded, *path, length + 1u);
    if (!xxemul_host_path_upgrade(upgraded, sizeof(upgraded))) return 0;
    if (!strcmp(upgraded, *path)) return 1;
    length = strlen(upgraded) + 1u;
    replacement = (char *)malloc(length);
    if (!replacement) return 0;
    memcpy(replacement, upgraded, length);
    free(*path);
    *path = replacement;
    return 1;
}

void xxemul_dos_files_state_discard(void *opaque)
{
    dos_state_prepared *prepared = (dos_state_prepared *)opaque;
    if (!prepared) return;
    if (prepared->session) dos_session_destroy(prepared->session, prepared->image_reused);
    free(prepared);
}

xxemul_status xxemul_dos_files_state_prepare(xxemul *emulator, const uint8_t *data, size_t size, void **result,
                                             char *error, size_t error_size)
{
    xxemul_state_cursor cursor = {data, size, 0u, 0};
    dos_state_prepared *prepared = NULL;
    dos_session *session = NULL, *live;
    xx_io_device **devices = NULL;
    uint8_t *device_used = NULL;
    uint32_t device_count = 0u, opened = 0u, index, tables;
    unsigned table, drive;
    const uint8_t *raw;
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    const char *problem = "The DOS session of the state file is malformed";

    *result = NULL;
    size_t raw_size = xxemul_state_get_u32(&cursor);
    if (!xxemul_state_avx_size(raw_size, offsetof(dos_session, suspended), DOS_MAX_PROCESS_DEPTH) || !(raw = xxemul_state_take(&cursor, raw_size))) {
        xxemul_state_message(error, error_size, "The DOS session of the state file was written by a different emulator build");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    prepared = (dos_state_prepared *)calloc(1u, sizeof(*prepared));
    session = (dos_session *)malloc(sizeof(*session));
    devices = (xx_io_device **)calloc(DOS_STATE_MAX_DEVICES, sizeof(*devices));
    device_used = (uint8_t *)calloc(DOS_STATE_MAX_DEVICES, 1u);
    if (!prepared || !session || !devices || !device_used) {
        free(session);
        session = NULL;
        status = XXEMUL_STATUS_OUT_OF_MEMORY;
        problem = "Out of memory while loading the DOS session";
        goto failed;
    }
    {
        size_t offsets[DOS_MAX_PROCESS_DEPTH];
        for (size_t i = 0; i < DOS_MAX_PROCESS_DEPTH; ++i)
            offsets[i] = offsetof(dos_session, parents) + i * sizeof(dos_parent) +
                         offsetof(dos_parent, state) + offsetof(xxemul_x86_state, ymm_hi);
        xxemul_state_avx_expand(session, offsetof(dos_session, suspended), raw, raw_size, offsets, DOS_MAX_PROCESS_DEPTH);
    }
    dos_state_clear_pointers(session);
    prepared->session = session;
    if (session->depth > DOS_MAX_PROCESS_DEPTH || session->current_drive >= DOS_DRIVE_COUNT) {
        session->depth = 0u; /* keeps the teardown inside the parent array */
        goto failed;
    }
    if (!xxemul_host_path_upgrade(session->program_host, sizeof(session->program_host)) ||
        !xxemul_host_path_upgrade(session->floppy_path[0], sizeof(session->floppy_path[0])) ||
        !xxemul_host_path_upgrade(session->floppy_path[1], sizeof(session->floppy_path[1]))) goto failed;
    for (drive = 0u; drive < DOS_DRIVE_COUNT; ++drive) {
        if (!xxemul_host_path_upgrade(session->drives[drive].root, sizeof(session->drives[drive].root)) ||
            !xxemul_host_path_upgrade(session->drives[drive].image_path, sizeof(session->drives[drive].image_path))) goto failed;
        DOS_STATE_TERMINATE(session->drives[drive].directory);
    }
    for (index = 0u; index < DOS_MAX_FCB_FILES; ++index)
        if (!xxemul_host_path_upgrade(session->fcb_files[index].host_path, sizeof(session->fcb_files[index].host_path))) goto failed;

    /* Mounted FAT images: keep the live image object when it is the same file
     * with the same access, else mount the saved path. */
    dos_lock();
    live = dos_find(emulator);
    for (drive = 0u; drive < DOS_DRIVE_COUNT; ++drive) {
        dos_drive *saved = &session->drives[drive];
        if (!saved->image_path[0]) continue;
        if (live && live->drives[drive].image && !strcmp(live->drives[drive].image_path, saved->image_path) &&
            !live->drives[drive].image_writable == !saved->image_writable) {
            saved->image = live->drives[drive].image;
            prepared->image_reused[drive] = 1u;
        }
    }
    if (live) memcpy(prepared->live_floppy, live->floppy_path, sizeof(prepared->live_floppy));
    dos_unlock();
    for (drive = 0u; drive < DOS_DRIVE_COUNT; ++drive) {
        dos_drive *saved = &session->drives[drive];
        xx_io_device *io;
        if (!saved->image_path[0] || saved->image) continue;
        io = xxemul_host_file_open(saved->image_path, saved->image_writable ? "r+b" : "rb");
        saved->image = io ? xxemul_fat_open(io, saved->image_writable) : NULL;
        if (!saved->image) {
            if (io) xx_io_close(io);
            xxemul_state_message(error, error_size, "Cannot re-attach the disk image '%s' as drive %c:", saved->image_path, (int)('A' + drive));
            status = XXEMUL_STATUS_IO_ERROR;
            problem = NULL;
            goto failed;
        }
    }

    /* Open files: re-open by path, never truncating, and restore the position. */
    device_count = xxemul_state_get_u32(&cursor);
    if (cursor.failed || device_count > DOS_STATE_MAX_DEVICES) goto failed;
    for (index = 0u; index < device_count; ++index) {
        uint8_t kind = xxemul_state_get_u8(&cursor);
        uint8_t file_drive = xxemul_state_get_u8(&cursor);
        uint8_t access = xxemul_state_get_u8(&cursor);
        uint64_t position = xxemul_state_get_u64(&cursor);
        char *path = xxemul_state_get_string(&cursor, DOS_MAX_PATH - 1u, NULL);
        xx_io_device *device = NULL;
        if (cursor.failed || access > 2u || position > (uint64_t)INT64_MAX ||
            (kind == DOS_STATE_HOST_FILE && !dos_state_upgrade_path(&path))) {
            free(path);
            goto failed;
        }
        if (kind == DOS_STATE_NULL_DEVICE) {
            device = xx_io_mem_open_ro("", 0u);
        } else if (kind == DOS_STATE_IMAGE_FILE && path && file_drive < DOS_DRIVE_COUNT && session->drives[file_drive].image) {
            xxemul_fat_file *fat_file = NULL;
            if (xxemul_fat_file_open(session->drives[file_drive].image, path, dos_fat_open_flags(access, 0), &fat_file) == XXEMUL_FAT_OK) {
                device = xxemul_fat_file_as_io(fat_file);
                if (!device) xxemul_fat_file_close(fat_file);
            }
        } else if (kind == DOS_STATE_HOST_FILE && path) {
            device = xxemul_host_file_open(path, access == 0u ? "rb" : "r+b");
        } else {
            free(path);
            goto failed;
        }
        if (device && kind != DOS_STATE_NULL_DEVICE && xx_io_seek64(device, (int64_t)position, SEEK_SET) != 0) {
            xx_io_close(device);
            device = NULL;
        }
        if (!device) {
            xxemul_state_message(error, error_size, "Cannot re-open the DOS file '%s' that was open when the state was saved",
                                 path ? path : "NUL");
            free(path);
            status = XXEMUL_STATUS_IO_ERROR;
            problem = NULL;
            goto failed;
        }
        free(path);
        devices[opened++] = device;
    }

    /* Handle tables. A handle takes over its open file as soon as it is stored. */
    tables = xxemul_state_get_u32(&cursor);
    if (cursor.failed || tables != session->depth + 1u) goto failed;
    for (table = 0u; table < tables; ++table) {
        dos_handle *handles = dos_state_table(session, table);
        for (index = 0u; index < DOS_MAX_HANDLES; ++index) {
            uint32_t known = xxemul_state_get_u32(&cursor);
            char *path = xxemul_state_get_string(&cursor, DOS_MAX_PATH - 1u, NULL);
            if (cursor.failed || (known != UINT32_MAX && known >= device_count) ||
                (!dos_drive_image(session, handles[index].drive) && !dos_state_upgrade_path(&path))) {
                free(path);
                goto failed;
            }
            handles[index].host_path = path;
            if (known != UINT32_MAX) {
                handles[index].device = devices[known];
                device_used[known] = 1u;
            }
        }
    }

    /* FCB files. */
    for (index = 0u; index < DOS_MAX_FCB_FILES; ++index) {
        dos_fcb_file *file = &session->fcb_files[index];
        uint8_t open = xxemul_state_get_u8(&cursor);
        uint64_t position = xxemul_state_get_u64(&cursor);
        if (cursor.failed || position > (uint64_t)INT64_MAX) goto failed;
        if (!open) continue;
        file->device = xxemul_host_file_open(file->host_path, "r+b");
        if (!file->device) file->device = xxemul_host_file_open(file->host_path, "rb");
        if (file->device && xx_io_seek64(file->device, (int64_t)position, SEEK_SET) != 0) {
            xx_io_close(file->device);
            file->device = NULL;
        }
        if (!file->device) {
            xxemul_state_message(error, error_size, "Cannot re-open the DOS file '%s' that was open when the state was saved", file->host_path);
            status = XXEMUL_STATUS_IO_ERROR;
            problem = NULL;
            goto failed;
        }
    }

    /* Directory searches, in their saved order. */
    for (table = 0u; table < tables; ++table) {
        dos_search **tail = dos_state_searches(session, table);
        uint32_t count = xxemul_state_get_u32(&cursor);
        if (cursor.failed || count > DOS_MAX_SEARCHES + 1u) goto failed;
        for (index = 0u; index < count; ++index) {
            dos_search *search = (dos_search *)calloc(1u, sizeof(*search));
            const uint8_t *records;
            if (!search) goto failed;
            *tail = search;
            tail = &search->next;
            search->dta = xxemul_state_get_u32(&cursor);
            search->count = xxemul_state_get_u32(&cursor);
            search->next_record = xxemul_state_get_u32(&cursor);
            if (cursor.failed || search->count > DOS_MAX_SEARCH_RESULTS || search->next_record > search->count) {
                search->count = 0u;
                goto failed;
            }
            records = xxemul_state_take(&cursor, search->count * sizeof(search->records[0]));
            if (!records && search->count) {
                search->count = 0u;
                goto failed;
            }
            if (search->count) {
                search->records = malloc(search->count * sizeof(search->records[0]));
                if (!search->records) {
                    search->count = 0u;
                    goto failed;
                }
                memcpy(search->records, records, search->count * sizeof(search->records[0]));
            }
        }
    }

    /* Attributes of temporary files, in their saved order. */
    {
        dos_temp_attributes **tail = &session->temp_attributes;
        uint32_t count = xxemul_state_get_u32(&cursor);
        if (cursor.failed || count > 4096u) goto failed;
        for (index = 0u; index < count; ++index) {
            char *path = xxemul_state_get_string(&cursor, DOS_MAX_PATH - 1u, NULL);
            dos_temp_attributes *entry = path ? (dos_temp_attributes *)calloc(1u, sizeof(*entry)) : NULL;
            if (!entry) {
                free(path);
                goto failed;
            }
            memcpy(entry->path, path, strlen(path) + 1u);
            free(path);
            if (!xxemul_host_path_upgrade(entry->path, sizeof(entry->path))) {
                free(entry);
                goto failed;
            }
            entry->attributes = xxemul_state_get_u16(&cursor);
            *tail = entry;
            tail = &entry->next;
        }
    }
    while (!cursor.failed && cursor.offset < cursor.size) {
        const uint32_t level = xxemul_state_get_u32(&cursor);
        const uint32_t bytes = xxemul_state_get_u32(&cursor);
        const size_t header = offsetof(dos_suspended_client, region);
        const uint8_t *record;
        dos_suspended_client *saved;
        uint32_t limit, next;
        if (level >= session->depth || session->suspended[level] ||
            bytes < XXEMUL_DPMI_HEAP_BASE - DPMI_TABLE_START || bytes > SIZE_MAX - header ||
            (uint64_t)bytes + DPMI_TABLE_START > emulator->region_size) goto failed;
        record = xxemul_state_take(&cursor, header + bytes);
        if (!record) goto failed;
        saved = session->suspended[level] = (dos_suspended_client *)malloc(header + bytes);
        if (!saved) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto failed; }
        memcpy(saved, record, header + bytes);
        memcpy(&limit, saved->allocation + (offsetof(xxemul, dos_dpmi_heap_limit) - offsetof(xxemul, dos_dpmi_next_selector)), sizeof(limit));
        memcpy(&next, saved->allocation + (offsetof(xxemul, dos_dpmi_heap_next) - offsetof(xxemul, dos_dpmi_next_selector)), sizeof(next));
        if (saved->bytes != bytes || next != bytes + DPMI_TABLE_START || limit > emulator->region_size ||
            next > (limit ? limit : XXEMUL_DPMI_HEAP_DEFAULT_LIMIT) ||
            saved->dispatch[offsetof(xxemul, dos_dpmi_owner_depth) - offsetof(xxemul, dos_dpmi_callbacks)] > level ||
            saved->dispatch[offsetof(xxemul, dos_dpmi_transition_depth) - offsetof(xxemul, dos_dpmi_callbacks)] > XXEMUL_DPMI_TRANSITIONS)
            goto failed;
    }
    if (cursor.failed || cursor.offset != cursor.size) goto failed;

    /* Floppies: a different (or newly attached) image must exist now; it is attached at commit. */
    for (drive = 0u; drive < 2u; ++drive) {
        const char *saved = session->floppy_path[drive];
        if (saved[0] && emulator->dos_floppy[drive] && !strcmp(saved, prepared->live_floppy[drive])) continue;
        if (!saved[0] && !emulator->dos_floppy[drive]) continue;
        if (saved[0]) {
            if (xxemul_host_path_kind(saved) != 1) {
                xxemul_state_message(error, error_size, "Cannot re-attach the floppy image '%s' as drive %c:", saved, (int)('A' + drive));
                status = XXEMUL_STATUS_IO_ERROR;
                problem = NULL;
                goto failed;
            }
        }
        prepared->floppy_change[drive] = 1u;
    }

    /* An open file no handle refers to would leak. */
    for (index = 0u; index < opened; ++index)
        if (!device_used[index]) goto failed;
    free(devices);
    free(device_used);
    *result = prepared;
    return XXEMUL_STATUS_OK;

failed:
    /* Files already owned by a handle are closed with the session. */
    for (index = 0u; index < opened; ++index)
        if (!device_used[index]) xx_io_close(devices[index]);
    free(devices);
    free(device_used);
    if (problem) xxemul_state_message(error, error_size, "%s", problem);
    xxemul_dos_files_state_discard(prepared);
    return status;
}

void xxemul_dos_files_state_commit(xxemul *emulator, void *opaque)
{
    dos_state_prepared *prepared = (dos_state_prepared *)opaque;
    dos_session *session = prepared->session, *old = NULL, **link;
    unsigned drive;

    dos_lock();
    for (link = &dos_sessions; *link != NULL; link = &(*link)->next) {
        if ((*link)->emulator == emulator) {
            old = *link;
            *link = old->next;
            break;
        }
    }
    session->emulator = emulator;
    session->next = dos_sessions;
    dos_sessions = session;
    dos_unlock();
    /* The replaced session closes its own files; reused images now belong to the new one. */
    if (old) dos_session_destroy(old, prepared->image_reused);

    for (drive = 0u; drive < 2u; ++drive) {
        char path[DOS_MAX_PATH];
        if (!prepared->floppy_change[drive]) continue;
        memcpy(path, session->floppy_path[drive], sizeof(path));
        if (path[0]) {
            /* Checked in prepare; a floppy that vanished since leaves the drive as it was. */
            if (xxemul_dos_attach_floppy(emulator, (char)('A' + drive), path) != XXEMUL_STATUS_OK)
                xxemul_dos_files_note_floppy(emulator, drive, emulator->dos_floppy[drive] ? prepared->live_floppy[drive] : "");
        } else if (emulator->dos_floppy[drive]) {
            xx_io_close(emulator->dos_floppy[drive]);
            emulator->dos_floppy[drive] = NULL;
        }
    }
    free(prepared);
}
