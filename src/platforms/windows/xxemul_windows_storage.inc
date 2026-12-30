/* SPDX-License-Identifier: MIT */

#define WIN_STORAGE_VTABLE_OFFSET UINT64_C(0x8700)
#define WIN_STREAM_VTABLE_OFFSET UINT64_C(0x8790)
#define WIN_STORAGE_THUNK_OFFSET UINT64_C(0x8800)

static const uint8_t win_storage_abi[] = {3, 1, 1, 6, 6, 6, 7, 5, 5, 2, 1, 5, 2, 3, 5, 2, 3, 3};
static const uint8_t win_stream_abi[] = {3, 1, 1, 4, 4, 4, 2, 5, 2, 1, 4, 4, 3, 2};

static void win_storage_memory_release(xxemul_windows *process, win_storage_memory *memory);

_Static_assert(WIN_STORAGE_VTABLE_OFFSET + sizeof(win_storage_abi) * 8u <= WIN_STREAM_VTABLE_OFFSET &&
                   WIN_STREAM_VTABLE_OFFSET + sizeof(win_stream_abi) * 8u <= WIN_STORAGE_THUNK_OFFSET &&
                   WIN_STORAGE_THUNK_OFFSET + (sizeof(win_storage_abi) + sizeof(win_stream_abi)) * WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET,
               "Structured storage guest COM entrypoints must fit in the reserved runtime gap");

static void win_storage_release_native(void *native)
{
    IUnknown *object = (IUnknown *)native;
    if (object) object->lpVtbl->Release(object);
}

typedef struct win_storage_file {
    ILockBytes *bytes;
    char path[WIN_HOST_PATH_CAPACITY];
    size_t references;
    int transacted, delete_on_release;
} win_storage_file;

/* Lock-bytes storage has no native file handle to enforce exclusive access.
 * Keep the path reserved until the last guest storage or stream releases it. */
static int win_storage_journal_busy(const xxemul_windows *process, const char *path, int subtree)
{
    for (size_t i = 0u; i < process->storage_count; ++i) {
        const win_storage_file *file = process->storage_objects[i].file;
        if (file && (subtree ? win_scratch_inside(file->path, path) : win_scratch_same_path(file->path, path))) return 1;
    }
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i)
        if (process->children[i].active && process->children[i].emulator &&
            win_storage_journal_busy(process->children[i].emulator->windows, path, subtree)) return 1;
    return 0;
}

static void win_storage_file_release(xxemul_windows *process, win_storage_file *file)
{
    if (file && !--file->references) {
        win_scratch *journal = win_scratch_at(process);
        if (file->delete_on_release && journal && !journal->committed && win_scratch_prepare(process)) {
            uint64_t before = win_scratch_footprint(process, file->path);
            if (!win_host_no_reparse(file->path, 0) || !win_host_file_delete(file->path) ||
                !win_scratch_record_change(process, file->path, XXEMUL_WINDOWS_SCRATCH_DELETE, NULL, before))
                win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        }
        file->bytes->lpVtbl->Release(file->bytes);
        free(file);
    }
}

static HRESULT win_storage_file_store(xxemul_windows *process, win_storage_file *file)
{
    STATSTG stat = {0};
    HGLOBAL global;
    HRESULT result = file->bytes->lpVtbl->Stat(file->bytes, &stat, STATFLAG_NONAME);
    if (FAILED(result)) return result;
    if (stat.cbSize.QuadPart > WIN_MAX_IO) return STG_E_MEDIUMFULL;
    result = GetHGlobalFromILockBytes(file->bytes, &global);
    if (FAILED(result)) return result;
    void *bytes = GlobalLock(global);
    if (!bytes) return E_OUTOFMEMORY;
    int ok = win_host_no_reparse(file->path, 1) &&
             win_guest_file_replace(process, file->path, bytes, (size_t)stat.cbSize.QuadPart);
    GlobalUnlock(global);
    if (!ok) {
        win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        return STG_E_WRITEFAULT;
    }
    return S_OK;
}

/* Native structured storage holds the file exclusively. Use its lock-bytes
 * interface in journal mode so each published version is a complete file. */
static HRESULT win_storage_file_open(xxemul_windows *process, const char *path, DWORD mode, int create,
                                     IStorage **storage, win_storage_file **backing)
{
    if ((create || (mode & 3u)) && !win_scratch_prepare(process)) return STG_E_MEDIUMFULL;
    DWORD attributes = win_host_get_attributes(path);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if (create && !(mode & STGM_CREATE)) return STG_E_FILEALREADYEXISTS;
        if ((create || (mode & 3u)) && (attributes & FILE_ATTRIBUTE_READONLY)) return STG_E_ACCESSDENIED;
    }
    win_storage_file *file = calloc(1u, sizeof(*file));
    if (!file) return E_OUTOFMEMORY;
    file->references = 1u;
    file->transacted = (mode & STGM_TRANSACTED) != 0;
    (void)win_copy(file->path, sizeof(file->path), path);
    HRESULT result = CreateILockBytesOnHGlobal(NULL, TRUE, &file->bytes);
    if (FAILED(result)) { free(file); return result; }
    if (!create) {
        xx_io_device *input = xxemul_host_file_open(path, "rb");
        if (!input) result = STG_E_FILENOTFOUND;
        else {
            int64_t size = xx_io_total_size(input);
            if (size < 0 || size > WIN_MAX_IO) result = STG_E_MEDIUMFULL;
            else {
                ULARGE_INTEGER offset = {0};
                uint8_t bytes[32768];
                while (offset.QuadPart < (uint64_t)size && SUCCEEDED(result)) {
                    uint64_t remaining = (uint64_t)size - offset.QuadPart;
                    ULONG count = remaining < sizeof(bytes) ? (ULONG)remaining : (ULONG)sizeof(bytes);
                    ULONG written = 0u;
                    if (xx_io_read(input, bytes, count) != (int64_t)count) { result = STG_E_READFAULT; break; }
                    result = file->bytes->lpVtbl->WriteAt(file->bytes, offset, bytes, count, &written);
                    if (written != count && SUCCEEDED(result)) result = STG_E_WRITEFAULT;
                    offset.QuadPart += written;
                }
            }
            xx_io_close(input);
        }
    }
    int delete_on_release = (mode & STGM_DELETEONRELEASE) != 0;
    if (SUCCEEDED(result)) {
        mode = (mode & ~(DWORD)(0x70u | STGM_DELETEONRELEASE)) | STGM_SHARE_EXCLUSIVE;
        result = create ? StgCreateDocfileOnILockBytes(file->bytes, mode, 0u, storage) :
                          StgOpenStorageOnILockBytes(file->bytes, NULL, mode, NULL, 0u, storage);
    }
    if (SUCCEEDED(result) && create) result = win_storage_file_store(process, file);
    if (SUCCEEDED(result)) {
        file->delete_on_release = delete_on_release;
        *backing = file;
    } else {
        win_storage_release_native(*storage);
        *storage = NULL;
        win_storage_file_release(process, file);
    }
    return result;
}

static void win_storage_destroy(xxemul_windows *process)
{
    for (size_t i = 0u; i < process->storage_count; ++i) {
        win_storage_object *object = &process->storage_objects[i];
        if (object->memory) win_storage_memory_release(process, object->memory);
        else win_storage_release_native(object->native);
        free(object->guest_name);
        win_storage_file_release(process, object->file);
    }
    free(process->storage_objects);
    process->storage_objects = NULL;
    process->storage_count = process->storage_capacity = 0u;
}

static win_storage_object *win_storage_at(xxemul_windows *process, uint64_t address, int stream)
{
    for (size_t i = 0u; address && i < process->storage_count; ++i) {
        win_storage_object *object = &process->storage_objects[i];
        if (object->address == address && object->stream == stream) return object;
    }
    return NULL;
}

/* A host stream or storage is retained only inside the guest process. */
static HRESULT win_storage_publish_object(xxemul_windows *process, void *native, int stream, uint64_t output,
                                          WCHAR *guest_name, win_storage_file *file, win_storage_memory *memory, uint64_t position)
{
    uint8_t width = win_word_size(process->emulator);
    size_t i, methods = stream ? sizeof(win_stream_abi) : sizeof(win_storage_abi);
    uint64_t address = 0u;
    uint64_t vtable = process->runtime_base + (stream ? WIN_STREAM_VTABLE_OFFSET : WIN_STORAGE_VTABLE_OFFSET);
    uint64_t thunks = process->runtime_base + WIN_STORAGE_THUNK_OFFSET + (stream ? sizeof(win_storage_abi) * WIN_THUNK_STRIDE : 0u);
    HRESULT error = E_OUTOFMEMORY;
    if (memory && memory->references == UINT_MAX) goto fail;
    for (i = 0u; i < process->storage_count; ++i)
        if (!process->storage_objects[i].address) break;
    if (i == process->storage_capacity) {
        size_t capacity = process->storage_capacity;
        if (capacity > SIZE_MAX / 2u / sizeof(win_storage_object)) goto fail;
        capacity = capacity ? capacity * 2u : 8u;
        win_storage_object *objects = realloc(process->storage_objects, capacity * sizeof(*objects));
        if (!objects) goto fail;
        process->storage_objects = objects;
        process->storage_capacity = capacity;
    }
    address = win_heap_alloc(process, width);
    if (!address) goto fail;
    error = STG_E_INVALIDPOINTER;
    for (size_t j = 0u; j < methods; ++j)
        if (!win_store(process, vtable + j * width, width, thunks + j * WIN_THUNK_STRIDE)) goto fail;
    if (!win_store(process, address, width, vtable) || !win_store(process, output, width, address)) goto fail;
    process->storage_objects[i] = (win_storage_object){.native = native, .guest_name = guest_name, .file = file, .memory = memory,
        .address = address, .position = position, .references = 1u, .stream = stream};
    if (memory) ++memory->references;
    if (file) ++file->references;
    if (i == process->storage_count) ++process->storage_count;
    return S_OK;

fail:
    if (address) win_allocation_release(process, win_find_allocation(process, address));
    win_storage_release_native(native);
    free(guest_name);
    return error;
}

static HRESULT win_storage_publish(xxemul_windows *process, void *native, int stream, uint64_t output, win_storage_file *file)
{
    return win_storage_publish_object(process, native, stream, output, NULL, file, NULL, 0u);
}

static HRESULT win_storage_publish_memory(xxemul_windows *process, win_storage_memory *memory, uint64_t position, uint64_t output)
{
    return win_storage_publish_object(process, NULL, 1, output, NULL, NULL, memory, position);
}

static HRESULT win_storage_get_global(xxemul_windows *process, const uint64_t *args)
{
    uint8_t width = win_word_size(process->emulator);
    if (!win_memory_span(process, args[1], width) || !win_store(process, args[1], width, 0u)) return E_INVALIDARG;
    win_storage_object *object = win_storage_at(process, args[0], 1);
    if (!object || !object->memory || !win_find_allocation(process, object->memory->handle)) return E_INVALIDARG;
    return win_store(process, args[1], width, object->memory->handle) ? S_OK : E_INVALIDARG;
}

static int win_storage_name(xxemul_windows *process, uint64_t address, WCHAR *name, size_t capacity);

static HRESULT win_storage_file_call(xxemul_windows *process, const uint64_t *args, int create)
{
    char guest[1024], path[WIN_HOST_PATH_CAPACITY];
    WCHAR native_path[MAX_PATH], guest_path[1024];
    IStorage *storage = NULL;
    uint8_t width = win_word_size(process->emulator);
    uint64_t output = args[create ? 3u : 5u];
    if (!win_memory_span(process, output, width) || !win_store(process, output, width, 0u)) return STG_E_INVALIDPOINTER;
    if (process->emulator->arch != XXEMUL_ARCH_X86 || !args[0]) return E_NOTIMPL;
    if (!create && (args[1] || args[3])) return E_NOTIMPL;
    if (win_guest_path_text(process, args[0], guest, sizeof(guest), 1) != WIN_PATH_OK) return STG_E_INVALIDNAME;
    if (!win_guest_path(process, guest, path, sizeof(path)) || win_equal(path, process->program_path)) return STG_E_ACCESSDENIED;
    if (!win_storage_name(process, args[0], guest_path, sizeof(guest_path) / sizeof(*guest_path))) return STG_E_INVALIDNAME;
    size_t length = wcslen(guest_path) + 1u;
    WCHAR *guest_name = (WCHAR *)malloc(length * sizeof(*guest_name));
    if (!guest_name) return E_OUTOFMEMORY;
    memcpy(guest_name, guest_path, length * sizeof(*guest_name));
    if (win_scratch_at(process)) {
        DWORD mode = (DWORD)args[create ? 1u : 2u];
        if ((!create && (mode & STGM_DELETEONRELEASE)) || (create ? args[2] : args[4])) {
            free(guest_name);
            return STG_E_INVALIDFLAG;
        }
        win_storage_file *backing = NULL;
        HRESULT status = win_storage_file_open(process, path, mode, create, &storage, &backing);
        if (SUCCEEDED(status)) {
            status = win_storage_publish_object(process, storage, 0, output, guest_name, backing, NULL, 0u);
            win_storage_file_release(process, backing);
            if (FAILED(status) && create) win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        } else free(guest_name);
        return status;
    }
    WCHAR *native = win_host_native(path, native_path, MAX_PATH);
    if (!native) {
        free(guest_name);
        return STG_E_INVALIDNAME;
    }
    HRESULT result = create ? StgCreateDocfile(native, (DWORD)args[1], (DWORD)args[2], &storage) :
                              StgOpenStorage(native, NULL, (DWORD)args[2], NULL, (DWORD)args[4], &storage);
    win_host_native_free(native, native_path);
    if (SUCCEEDED(result)) return win_storage_publish_object(process, storage, 0, output, guest_name, NULL, NULL, 0u);
    free(guest_name);
    return result;
}

static int win_storage_name(xxemul_windows *process, uint64_t address, WCHAR *name, size_t capacity)
{
    if (!address) return 0;
    for (size_t i = 0u; i < capacity; ++i) {
        uint64_t ch;
        if (!win_load(process, address + i * 2u, 2u, &ch)) return 0;
        name[i] = (WCHAR)ch;
        if (!ch) return 1;
    }
    return 0;
}

static HRESULT win_storage_stat(xxemul_windows *process, const STATSTG *stat, uint64_t output)
{
    uint8_t bytes[80] = {0};
    uint8_t width = win_word_size(process->emulator);
    size_t size = width == 8u ? 80u : 72u, offset = width == 8u ? 16u : 8u;
    uint64_t name = 0u;
    if (!win_memory_span(process, output, size)) return STG_E_INVALIDPOINTER;
    if (stat->pwcsName) {
        size_t length = wcslen(stat->pwcsName) + 1u;
        if (length > WIN_MAX_IO / sizeof(WCHAR)) return E_OUTOFMEMORY;
        name = win_ole_task_alloc(process, length * sizeof(WCHAR));
        if (!name) return E_OUTOFMEMORY;
        if (!win_write(process, name, stat->pwcsName, length * sizeof(WCHAR))) goto fail;
    }
    if (width == 8u) win_put64(bytes, name);
    else win_put32(bytes, (uint32_t)name);
    win_put32(bytes + width, stat->type);
    win_put64(bytes + offset, stat->cbSize.QuadPart);
    memcpy(bytes + offset + 8u, &stat->mtime, sizeof(FILETIME));
    memcpy(bytes + offset + 16u, &stat->ctime, sizeof(FILETIME));
    memcpy(bytes + offset + 24u, &stat->atime, sizeof(FILETIME));
    win_put32(bytes + offset + 32u, stat->grfMode);
    win_put32(bytes + offset + 36u, stat->grfLocksSupported);
    memcpy(bytes + offset + 40u, &stat->clsid, sizeof(CLSID));
    win_put32(bytes + offset + 56u, stat->grfStateBits);
    if (win_write(process, output, bytes, size)) return S_OK;
fail:
    if (name) win_ole_task_free(process, name);
    return STG_E_INVALIDPOINTER;
}

#include "xxemul_windows_storage_stream.inc"
#include "xxemul_windows_storage_memory.inc"

static HRESULT win_storage_open_child(xxemul_windows *process, win_storage_object *object, unsigned method, const uint64_t *args)
{
    IStorage *storage = (IStorage *)object->native;
    WCHAR name[1024];
    uint64_t output = args[method == 6u ? 6u : 5u];
    uint8_t width = win_word_size(process->emulator);
    if (!win_memory_span(process, output, width) || !win_store(process, output, width, 0u)) return STG_E_INVALIDPOINTER;
    if (!win_storage_name(process, args[1], name, sizeof(name) / sizeof(*name))) return STG_E_INVALIDNAME;
    if (method <= 4u) {
        IStream *child = NULL;
        HRESULT result;
        if (method == 3u) result = storage->lpVtbl->CreateStream(storage, name, (DWORD)args[2], (DWORD)args[3], (DWORD)args[4], &child);
        else if (args[2]) return STG_E_INVALIDPARAMETER;
        else result = storage->lpVtbl->OpenStream(storage, name, NULL, (DWORD)args[3], (DWORD)args[4], &child);
        return FAILED(result) ? result : win_storage_publish(process, child, 1, output, object->file);
    }
    IStorage *child = NULL;
    HRESULT result;
    if (method == 5u) result = storage->lpVtbl->CreateStorage(storage, name, (DWORD)args[2], (DWORD)args[3], (DWORD)args[4], &child);
    else if (args[2] || args[4]) return E_NOTIMPL;
    else result = storage->lpVtbl->OpenStorage(storage, name, NULL, (DWORD)args[3], NULL, (DWORD)args[5], &child);
    return FAILED(result) ? result : win_storage_publish(process, child, 0, output, object->file);
}

static HRESULT win_storage_call(xxemul_windows *process, win_storage_object *object, unsigned method, const uint64_t *args)
{
    IStorage *storage = (IStorage *)object->native;
    if (method >= 3u && method <= 6u) return win_storage_open_child(process, object, method, args);
    switch (method) {
    case 7u: {
        win_storage_object *other = win_storage_at(process, args[4], 0);
        if (args[1] || args[2] || args[3] || !other) return E_NOTIMPL;
        return storage->lpVtbl->CopyTo(storage, 0u, NULL, NULL, (IStorage *)other->native);
    }
    case 9u: return storage->lpVtbl->Commit(storage, (DWORD)args[1]);
    case 10u: return storage->lpVtbl->Revert(storage);
    case 12u:
    case 13u: {
        WCHAR first[1024], second[1024];
        if (!win_storage_name(process, args[1], first, sizeof(first) / sizeof(*first))) return STG_E_INVALIDNAME;
        if (method == 12u) return storage->lpVtbl->DestroyElement(storage, first);
        if (!win_storage_name(process, args[2], second, sizeof(second) / sizeof(*second))) return STG_E_INVALIDNAME;
        return storage->lpVtbl->RenameElement(storage, first, second);
    }
    case 15u: {
        CLSID class_id;
        if (!win_read(process, args[1], &class_id, sizeof(class_id))) return STG_E_INVALIDPOINTER;
        return storage->lpVtbl->SetClass(storage, &class_id);
    }
    case 16u: return storage->lpVtbl->SetStateBits(storage, (DWORD)args[1], (DWORD)args[2]);
    case 17u: {
        STATSTG stat = {0};
        DWORD flags = (DWORD)args[2];
        HRESULT result = storage->lpVtbl->Stat(storage, &stat, object->guest_name ? flags | STATFLAG_NONAME : flags);
        if (SUCCEEDED(result)) {
            if (object->guest_name && !(flags & STATFLAG_NONAME)) stat.pwcsName = object->guest_name;
            result = win_storage_stat(process, &stat, args[1]);
        }
        if (stat.pwcsName != object->guest_name) CoTaskMemFree(stat.pwcsName);
        return result;
    }
    default: return E_NOTIMPL;
    }
}

static uint32_t win_storage_interface(xxemul_windows *process, win_storage_object *object, unsigned method, const uint64_t *args)
{
    if (method == 0u) {
        static const uint8_t iid_sequential[16] = {0x30,0x3a,0x73,0x0c,0x1c,0x2a,0xce,0x11,0xad,0xe5,0,0xaa,0,0x44,0x77,0x3d};
        uint8_t iid[16], expected[16];
        uint8_t width = win_word_size(process->emulator);
        if (!win_memory_span(process, args[2], width) || !win_store(process, args[2], width, 0u) ||
            !win_read(process, args[1], iid, sizeof(iid))) return (uint32_t)E_POINTER;
        memcpy(expected, win_rpc_iunknown, sizeof(expected));
        expected[0] = object->stream ? 0x0cu : 0x0bu;
        if (memcmp(iid, win_rpc_iunknown, sizeof(iid)) && memcmp(iid, expected, sizeof(iid)) &&
            (!object->stream || memcmp(iid, iid_sequential, sizeof(iid)))) return (uint32_t)E_NOINTERFACE;
        if (object->references == UINT32_MAX) return (uint32_t)E_OUTOFMEMORY;
        if (!win_store(process, args[2], width, object->address)) return (uint32_t)E_POINTER;
        ++object->references;
        return 0u;
    }
    if (method == 1u) {
        if (object->references < UINT32_MAX) ++object->references;
        return object->references;
    }
    if (method == 2u) {
        if (--object->references) return object->references;
        if (object->memory) win_storage_memory_release(process, object->memory);
        else win_storage_release_native(object->native);
        free(object->guest_name);
        win_storage_file_release(process, object->file);
        win_allocation_release(process, win_find_allocation(process, object->address));
        memset(object, 0, sizeof(*object));
        return 0u;
    }
    if (object->memory) return (uint32_t)win_storage_memory_call(process, object, method, args);
    win_storage_file *file = object->file;
    int stream = object->stream;
    if (file && !stream && method == 7u) {
        win_storage_object *destination = win_storage_at(process, args[4], 0);
        file = destination ? destination->file : NULL;
    }
    int mutating = stream ? method == 4u || method == 6u || method == 8u :
                            method == 3u || method == 5u || method == 7u || method == 9u ||
                            method == 12u || method == 13u || method == 15u || method == 16u;
    if (file && mutating && (!win_scratch_at(process) || !win_scratch_prepare(process))) return (uint32_t)STG_E_MEDIUMFULL;
    int publish = file && mutating && (!file->transacted || (!stream && method == 9u && object->guest_name));
    HRESULT status = stream ? win_storage_stream_call(process, object, method, args) : win_storage_call(process, object, method, args);
    if (publish && SUCCEEDED(status)) status = win_storage_file_store(process, file);
    if (file && mutating && (status == E_OUTOFMEMORY || status == STG_E_WRITEFAULT || status == STG_E_MEDIUMFULL))
        win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
    return (uint32_t)status;
}

static int win_storage_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    uint64_t first = process->runtime_base + WIN_STORAGE_THUNK_OFFSET;
    size_t total = sizeof(win_storage_abi) + sizeof(win_stream_abi);
    if (process->emulator->arch != XXEMUL_ARCH_X86 || ip < first || ip - first >= total * WIN_THUNK_STRIDE ||
        (ip - first) % WIN_THUNK_STRIDE) return 0;
    size_t index = (size_t)((ip - first) / WIN_THUNK_STRIDE);
    int stream = index >= sizeof(win_storage_abi);
    unsigned method = (unsigned)(stream ? index - sizeof(win_storage_abi) : index);
    uint8_t width = win_word_size(process->emulator);
    unsigned count = stream ? win_stream_abi[method] : win_storage_abi[method];
    int split = stream && width == 4u && method >= 5u && method <= 7u;
    int lock_region = stream && width == 4u && (method == 10u || method == 11u);
    unsigned stack_words = count + (unsigned)split + 2u * (unsigned)lock_region;
    uint64_t args[7] = {0}, return_address;
    xxemul_x86_state *cpu = &process->emulator->x86;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, cpu->gpr[XXEMUL_X86_RSP], width, &return_address)) return 1;
    for (unsigned i = 0u; i < stack_words; ++i)
        if (!win_get_arg(process, (uint8_t)i, &args[i])) return 1;
    if (split) {
        unsigned offset = method == 7u ? 2u : 1u;
        args[offset] |= args[offset + 1u] << 32u;
        for (unsigned i = offset + 1u; i < count; ++i) args[i] = args[i + 1u];
    }
    win_storage_object *object = win_storage_at(process, args[0], stream);
    if (!object) return 1;
    cpu->gpr[XXEMUL_X86_RAX] = win_storage_interface(process, object, method, args);
    cpu->ip = return_address;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u * (stack_words + 1u);
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = return_address;
        info->size = 1u;
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}
