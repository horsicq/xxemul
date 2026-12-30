/* SPDX-License-Identifier: MIT */

#if defined(_WIN32)

#define WIN_TYPELIB_THUNK_OFFSET UINT64_C(0x9000)
#define WIN_TYPELIB_RETURN_OFFSET UINT64_C(0x9260)
#define WIN_TYPELIB_MAX_NAMES 64u
#define WIN_TYPELIB_MAX_NAME_LENGTH 1024u

static const uint8_t win_typelib_abi[] = {3, 1, 1, 1, 3, 3, 3, 2, 2, 6, 4, 7, 2};
static const uint8_t win_typeinfo_abi[] = {3, 1, 1, 2, 2, 3, 3, 5, 3, 3, 4, 8, 6, 6, 3, 4, 4, 3, 3, 2, 2, 2};
static const GUID win_itypelib = {0x00020402, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID win_itypeinfo = {0x00020401, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

_Static_assert(WIN_TYPELIB_THUNK_OFFSET + (sizeof(win_typelib_abi) + sizeof(win_typeinfo_abi)) * WIN_THUNK_STRIDE <= WIN_TYPELIB_RETURN_OFFSET &&
                   WIN_TYPELIB_RETURN_OFFSET + WIN_THUNK_STRIDE < 0x10000u,
               "Automation object entrypoints must fit before the loader module records");

typedef struct win_typelib_object {
    uint64_t address;
    IUnknown *native;
    uint32_t references;
    uint8_t info;
} win_typelib_object;

typedef struct win_typeinfo_plan {
    uint64_t args[16], retval;
    uint16_t retval_type, float_mask;
    uint8_t count, slot;
} win_typeinfo_plan;

typedef struct win_typeinfo_invoke_frame {
    xxemul_x86_state caller;
    uint64_t return_ip, stack_after, retval, output;
    uint32_t thread, mxcsr;
    uint16_t control, retval_type;
    uint16_t outer_frame;
} win_typeinfo_invoke_frame;

typedef struct win_typelib_state {
    win_typelib_object *objects;
    size_t count, capacity;
    uint64_t tables[2];
    uint16_t active_frames[WIN_MAX_THREADS];
    win_typeinfo_invoke_frame frames[WIN_MAX_THREADS * 2u];
} win_typelib_state;

static win_typelib_object *win_typelib_at(xxemul_windows *process, uint64_t address)
{
    const win_typelib_state *state = process->type_libraries;
    for (size_t i = 0u; state && address && i < state->count; ++i)
        if (state->objects[i].address == address) return &state->objects[i];
    return NULL;
}

static void win_typelib_destroy(xxemul_windows *process)
{
    win_typelib_state *state = process->type_libraries;
    if (!state) return;
    for (size_t i = 0u; i < state->count; ++i) win_storage_release_native(state->objects[i].native);
    free(state->objects);
    free(state);
}

static uint64_t win_typelib_vtable(xxemul_windows *process, win_typelib_state *state, int info)
{
    if (state->tables[info]) return state->tables[info];
    const size_t count = info ? sizeof(win_typeinfo_abi) : sizeof(win_typelib_abi);
    const size_t first = info ? sizeof(win_typelib_abi) : 0u;
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t table = win_heap_alloc(process, count * width);
    if (!table) return 0u;
    for (size_t i = 0u; i < count; ++i) {
        uint64_t thunk = process->runtime_base + WIN_TYPELIB_THUNK_OFFSET + (first + i) * WIN_THUNK_STRIDE;
        if (!win_store(process, table + i * width, width, thunk)) {
            win_apartment_free_guest(process, table);
            return 0u;
        }
    }
    state->tables[info] = table;
    return table;
}

/* The native reference is consumed, including when publication fails. */
static HRESULT win_typelib_publish(xxemul_windows *process, IUnknown *native, int info, uint64_t output)
{
    if (!native) return E_UNEXPECTED;
    win_typelib_state *state = process->type_libraries;
    if (!state) {
        state = calloc(1u, sizeof(*state));
        if (!state) goto out_of_memory;
        process->type_libraries = state;
    }
    for (size_t i = 0u; i < state->count; ++i) {
        win_typelib_object *object = &state->objects[i];
        if (object->native != native || object->info != info) continue;
        if (object->references == UINT32_MAX) goto out_of_memory;
        native->lpVtbl->Release(native);
        if (!win_store(process, output, win_word_size(process->emulator), object->address)) return E_POINTER;
        ++object->references;
        return S_OK;
    }
    size_t i;
    for (i = 0u; i < state->count && state->objects[i].address; ++i) {}
    if (i == state->capacity) {
        if (state->capacity > SIZE_MAX / 2u / sizeof(*state->objects)) goto out_of_memory;
        size_t capacity = state->capacity ? state->capacity * 2u : 16u;
        win_typelib_object *objects = realloc(state->objects, capacity * sizeof(*objects));
        if (!objects) goto out_of_memory;
        state->objects = objects;
        state->capacity = capacity;
    }
    const uint64_t table = win_typelib_vtable(process, state, info);
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t address = table ? win_heap_alloc(process, width) : 0u;
    if (!address) goto out_of_memory;
    if (!win_store(process, address, width, table) || !win_store(process, output, width, address)) {
        win_apartment_free_guest(process, address);
        native->lpVtbl->Release(native);
        return E_POINTER;
    }
    state->objects[i] = (win_typelib_object){.address = address, .native = native, .references = 1u, .info = (uint8_t)info};
    if (i == state->count) ++state->count;
    return S_OK;

out_of_memory:
    native->lpVtbl->Release(native);
    return E_OUTOFMEMORY;
}

static int win_typelib_signature(const void *bytes, size_t size)
{
    return size >= 4u && (!memcmp(bytes, "MSFT", 4u) || !memcmp(bytes, "SLTG", 4u));
}

static BOOL CALLBACK win_typelib_first_resource(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR destination)
{
    *(HRSRC *)destination = FindResourceW(module, name, type);
    return FALSE;
}

static HRESULT win_typelib_reflect_resource(xxemul_windows *process, HMODULE module, ITypeLib **library)
{
    HRSRC resource = NULL;
    (void)EnumResourceNamesW(module, L"TYPELIB", win_typelib_first_resource, (LONG_PTR)&resource);
    DWORD size = resource ? SizeofResource(module, resource) : 0u;
    HGLOBAL loaded = size && size <= WIN_MAX_IO ? LoadResource(module, resource) : NULL;
    const void *bytes = loaded ? LockResource(loaded) : NULL;
    if (!bytes || !win_typelib_signature(bytes, size)) return TYPE_E_CANTLOADLIBRARY;

    /* OleAut32 sees only a standalone type-library blob. A PE resource is
     * never passed to the executable loader or registered on the host. */
    win_scratch *journal = win_scratch_at(process);
    if (journal) {
        char directory[WIN_HOST_PATH_CAPACITY], path[WIN_HOST_PATH_CAPACITY];
        if (!win_scratch_prepare(process) || !win_scratch_make_directory(journal->root, directory, sizeof(directory)))
            return TYPE_E_IOERROR;
        HRESULT status = TYPE_E_IOERROR;
        if (win_scratch_join(path, sizeof(path), directory, "type.tlb")) {
            HANDLE file = win_host_create_file(path, GENERIC_WRITE, 0u, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY);
            if (file != INVALID_HANDLE_VALUE) {
                DWORD written = 0u;
                BOOL stored = WriteFile(file, bytes, size, &written, NULL);
                CloseHandle(file);
                if (stored && written == size) {
                    wchar_t buffer[MAX_PATH];
                    wchar_t *native = win_host_native_long(path, buffer, MAX_PATH);
                    if (native) status = LoadTypeLibEx(native, REGKIND_NONE, library);
                    win_host_native_free(native, buffer);
                }
            }
        }
        (void)win_scratch_remove_tree(directory);
        return status;
    }
    WCHAR directory[MAX_PATH + 1u], path[MAX_PATH + 1u];
    DWORD length = GetTempPathW(MAX_PATH + 1u, directory);
    if (!length || length >= MAX_PATH + 1u || !GetTempFileNameW(directory, L"cxt", 0u, path)) return TYPE_E_IOERROR;
    HRESULT result = TYPE_E_IOERROR;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0u, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0u;
        BOOL stored = WriteFile(file, bytes, size, &written, NULL);
        CloseHandle(file);
        if (stored && written == size) result = LoadTypeLibEx(path, REGKIND_NONE, library);
    }
    DeleteFileW(path);
    return result;
}

static HRESULT win_typelib_reflect(xxemul_windows *process, const WCHAR *path, ITypeLib **library)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return TYPE_E_CANTLOADLIBRARY;
    uint8_t bytes[4];
    DWORD length = 0u;
    HRESULT result = TYPE_E_CANTLOADLIBRARY;
    if (ReadFile(file, bytes, sizeof(bytes), &length, NULL) && length == sizeof(bytes)) {
        if (win_typelib_signature(bytes, sizeof(bytes))) {
            result = LoadTypeLibEx(path, REGKIND_NONE, library);
        } else if (bytes[0] == 'M' && bytes[1] == 'Z') {
            HMODULE resource = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
            if (resource) {
                result = win_typelib_reflect_resource(process, resource, library);
                FreeLibrary(resource);
            }
        }
    }
    CloseHandle(file);
    return result;
}

static HRESULT win_typelib_load(xxemul_windows *process, const uint64_t *args, int extended)
{
    char guest[1024], path[WIN_HOST_PATH_CAPACITY];
    WCHAR native_path[MAX_PATH];
    uint64_t output = args[extended ? 2u : 1u];
    if (!output || !win_store(process, output, win_word_size(process->emulator), 0u)) return E_INVALIDARG;
    if (process->emulator->arch != XXEMUL_ARCH_X86) return E_NOTIMPL;
    if (extended && (uint32_t)args[1] != REGKIND_DEFAULT && (uint32_t)args[1] != REGKIND_NONE) return E_NOTIMPL;
    if (win_guest_path_text(process, args[0], guest, sizeof(guest), 1) != WIN_PATH_OK) return E_INVALIDARG;
    if (!win_guest_path(process, guest, path, sizeof(path))) return TYPE_E_CANTLOADLIBRARY;
    WCHAR *native = win_host_native_long(path, native_path, MAX_PATH);
    if (!native) return TYPE_E_CANTLOADLIBRARY;
    ITypeLib *library = NULL;
    HRESULT result = win_typelib_reflect(process, native, &library);
    win_host_native_free(native, native_path);
    return SUCCEEDED(result) ? win_typelib_publish(process, (IUnknown *)library, 0, output) : result;
}

static HRESULT win_typeinfo_ids(xxemul_windows *process, ITypeInfo *type, uint64_t names, uint32_t count, uint64_t ids)
{
    const uint8_t width = win_word_size(process->emulator);
    if (!count || count > WIN_TYPELIB_MAX_NAMES || !names || !ids ||
        !win_memory_span(process, names, count * width) || !win_memory_span(process, ids, count * 4u)) return E_INVALIDARG;
    WCHAR *strings = calloc(count, WIN_TYPELIB_MAX_NAME_LENGTH * sizeof(*strings));
    if (!strings) return E_OUTOFMEMORY;
    WCHAR *native_names[WIN_TYPELIB_MAX_NAMES];
    MEMBERID native_ids[WIN_TYPELIB_MAX_NAMES];
    HRESULT result = E_INVALIDARG;
    for (uint32_t i = 0u; i < count; ++i) {
        uint64_t address;
        native_ids[i] = MEMBERID_NIL;
        native_names[i] = strings + i * WIN_TYPELIB_MAX_NAME_LENGTH;
        if (!win_load(process, names + i * width, width, &address) ||
            !win_storage_name(process, address, native_names[i], WIN_TYPELIB_MAX_NAME_LENGTH)) goto done;
    }
    result = type->lpVtbl->GetIDsOfNames(type, native_names, count, native_ids);
    for (uint32_t i = 0u; i < count; ++i) {
        if (!win_store(process, ids + i * 4u, 4u, (uint32_t)native_ids[i])) {
            result = E_POINTER;
            break;
        }
    }
done:
    free(strings);
    return result;
}

static HRESULT win_typelib_library_slot(xxemul_windows *process, ITypeLib *library, unsigned slot, const uint64_t *args)
{
    ITypeInfo *type = NULL;
    const uint8_t width = win_word_size(process->emulator);
    HRESULT result;
    if (slot < 4u || slot > 6u) return E_NOTIMPL;
    if (!args[2] || !win_store(process, args[2], slot == 5u ? 4u : width, 0u)) return E_POINTER;
    if (slot == 4u) {
        result = library->lpVtbl->GetTypeInfo(library, (UINT)args[1], &type);
    } else if (slot == 5u) {
        TYPEKIND kind;
        result = library->lpVtbl->GetTypeInfoType(library, (UINT)args[1], &kind);
        if (SUCCEEDED(result) && !win_store(process, args[2], 4u, kind)) result = E_POINTER;
        return result;
    } else {
        GUID iid;
        if (!args[1] || !win_read(process, args[1], &iid, sizeof(iid))) return E_POINTER;
        result = library->lpVtbl->GetTypeInfoOfGuid(library, &iid, &type);
    }
    return SUCCEEDED(result) ? win_typelib_publish(process, (IUnknown *)type, 1, args[2]) : result;
}

static uint32_t win_typelib_call(xxemul_windows *process, win_typelib_object *object, unsigned slot, const uint64_t *args)
{
    const uint8_t width = win_word_size(process->emulator);
    if (slot == 0u) {
        GUID iid;
        if (!args[2] || !win_store(process, args[2], width, 0u) || !args[1] || !win_read(process, args[1], &iid, sizeof(iid))) return (uint32_t)E_POINTER;
        const GUID *specific = object->info ? &win_itypeinfo : &win_itypelib;
        if (memcmp(&iid, specific, sizeof(iid)) && memcmp(&iid, win_rpc_iunknown, sizeof(iid))) return (uint32_t)E_NOINTERFACE;
        if (object->references == UINT32_MAX) return (uint32_t)E_OUTOFMEMORY;
        if (!win_store(process, args[2], width, object->address)) return (uint32_t)E_POINTER;
        ++object->references;
        return S_OK;
    }
    if (slot == 1u) {
        if (object->references != UINT32_MAX) ++object->references;
        return object->references;
    }
    if (slot == 2u) {
        uint32_t references = --object->references;
        if (!references) {
            win_storage_release_native(object->native);
            win_apartment_free_guest(process, object->address);
            memset(object, 0, sizeof(*object));
        }
        return references;
    }
    if (object->info) {
        ITypeInfo *native = (ITypeInfo *)object->native;
        if (slot == 10u) return (uint32_t)win_typeinfo_ids(process, native, args[1], (uint32_t)args[2], args[3]);
        return (uint32_t)E_NOTIMPL;
    }
    ITypeLib *native = (ITypeLib *)object->native;
    if (slot == 3u) return native->lpVtbl->GetTypeInfoCount(native);
    return (uint32_t)win_typelib_library_slot(process, native, slot, args);
}


#include "xxemul_windows_typeinfo_invoke.inc"

static void win_typelib_abandon_thread(xxemul_windows *process, unsigned slot, uint32_t thread)
{
    win_typelib_state *state = process->type_libraries;
    if (!state) return;
    state->active_frames[slot] = 0u;
    for (size_t i = 0u; i < sizeof(state->frames) / sizeof(*state->frames); ++i) {
        win_typeinfo_invoke_frame *frame = &state->frames[i];
        if (frame->thread != thread) continue;
        win_apartment_free_guest(process, frame->retval);
        memset(frame, 0, sizeof(*frame));
    }
}

static HRESULT win_typeinfo_begin(xxemul_windows *process, ITypeInfo *type, const uint64_t *args, uint64_t return_ip,
                                  xxemul_step_info *info, int *entered)
{
    win_typelib_state *state = process->type_libraries;
    xxemul_x86_state *cpu = &process->emulator->x86;
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t outer = cpu->gpr[XXEMUL_X86_RSP];
    const unsigned thread_slot = process->thread_current;
    *entered = 0;
    uint8_t empty_variant[24] = {0};
    if (args[5] && !win_write(process, args[5], empty_variant, width == 8u ? 24u : 16u)) return E_POINTER;
    win_typeinfo_invoke_frame *frame = NULL;
    size_t index = 0u;
    for (; index < sizeof(state->frames) / sizeof(*state->frames); ++index) {
        if (!state->frames[index].thread) {
            frame = &state->frames[index];
            break;
        }
    }
    if (!frame) return E_OUTOFMEMORY;
    win_typeinfo_plan plan = {0};
    HRESULT result = win_typeinfo_decode_invoke(process, type, args, &plan);
    if (FAILED(result)) goto failed;
    uint64_t method;
    if (!plan.count || plan.count > sizeof(plan.args) / sizeof(*plan.args) ||
        !win_variant_reference_method(process, args[1], plan.slot, &method)) {
        result = E_POINTER;
        goto failed;
    }
    const size_t frame_length = width == 8u ? 40u + (plan.count > 4u ? (plan.count - 4u) * 8u : 0u) : 4u * (plan.count + 1u);
    result = E_POINTER;
    if (outer < frame_length + 32u) goto failed;
    const uint64_t stack = width == 8u ? ((outer - frame_length) & ~UINT64_C(15)) - 8u : outer - frame_length;
    uint8_t bytes[8u * (16u + 1u)] = {0};
    const uint64_t sentinel = process->runtime_base + WIN_TYPELIB_RETURN_OFFSET;
    if (width == 8u) {
        win_put64(bytes, sentinel);
        for (unsigned i = 4u; i < plan.count; ++i) win_put64(bytes + 40u + (i - 4u) * 8u, plan.args[i]);
    } else {
        win_put32(bytes, (uint32_t)sentinel);
        for (unsigned i = 0u; i < plan.count; ++i) win_put32(bytes + (i + 1u) * 4u, (uint32_t)plan.args[i]);
    }
    if (!win_write(process, stack, bytes, frame_length)) goto failed;
    *frame = (win_typeinfo_invoke_frame){.caller = *cpu, .thread = process->threads[thread_slot].id,
        .return_ip = return_ip, .stack_after = stack + (width == 8u ? 8u : frame_length),
        .output = args[5], .retval = plan.retval, .retval_type = plan.retval_type,
        .control = process->emulator->x87_control, .mxcsr = process->emulator->x86_mxcsr,
        .outer_frame = state->active_frames[thread_slot]};
    state->active_frames[thread_slot] = (uint16_t)(index + 1u);
    if (width == 8u) {
        static const unsigned registers[] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
        for (unsigned i = 0u; i < plan.count && i < 4u; ++i) {
            if (plan.float_mask & (1u << i)) {
                memset(&cpu->xmm[i], 0, sizeof(cpu->xmm[i]));
                win_put64((uint8_t *)&cpu->xmm[i], plan.args[i]);
            } else cpu->gpr[registers[i]] = plan.args[i];
        }
    }
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = method;
        info->size = 1u;
    }
    cpu->gpr[XXEMUL_X86_RSP] = stack;
    cpu->ip = method;
    *entered = 1;
    return S_OK;

failed:
    win_apartment_free_guest(process, plan.retval);
    return result;
}

static xxemul_status win_typeinfo_resume(xxemul_windows *process, xxemul_step_info *info)
{
    win_typelib_state *state = process->type_libraries;
    if (!state) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const unsigned thread = process->thread_current;
    uint16_t index = state->active_frames[thread];
    if (!index || index > sizeof(state->frames) / sizeof(*state->frames)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_typeinfo_invoke_frame *frame = &state->frames[index - 1u];
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (frame->thread != process->threads[thread].id || frame->stack_after != cpu->gpr[XXEMUL_X86_RSP])
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    HRESULT result = (HRESULT)cpu->gpr[XXEMUL_X86_RAX];
    const uint8_t width = win_word_size(process->emulator);
    if (frame->retval) {
        uint8_t variant[24] = {0};
        size_t variant_size = width == 8u ? 24u : 16u;
        if (frame->retval_type == VT_VARIANT) {
            if (SUCCEEDED(result) && frame->output) {
                if (!win_read(process, frame->retval, variant, variant_size) || !win_write(process, frame->output, variant, variant_size))
                    result = E_POINTER;
            } else {
                uint64_t ignored;
                (void)win_variant_clear(process, frame->retval, &ignored);
            }
        } else {
            win_put16(variant, frame->retval_type);
            if (!win_read(process, frame->retval, variant + 8u, 8u)) result = E_POINTER;
            if (SUCCEEDED(result) && frame->output && !win_write(process, frame->output, variant, variant_size)) result = E_POINTER;
            if (frame->retval_type == VT_BSTR && (FAILED(result) || !frame->output))
                win_bstr_free(process, width == 8u ? win_le64(variant + 8u) : win_le32(variant + 8u));
        }
        win_apartment_free_guest(process, frame->retval);
    }
    const uint64_t trap = cpu->ip, return_ip = frame->return_ip;
    *cpu = frame->caller;
    process->emulator->x87_control = frame->control;
    process->emulator->x86_mxcsr = frame->mxcsr;
    state->active_frames[thread] = frame->outer_frame;
    memset(frame, 0, sizeof(*frame));
    win_apartment_return_value(process, return_ip, 8u, (uint32_t)result, info);
    if (info) info->address = trap;
    return XXEMUL_STATUS_OK;
}

static int win_typelib_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    const uint64_t first = process->runtime_base + WIN_TYPELIB_THUNK_OFFSET;
    if (ip == process->runtime_base + WIN_TYPELIB_RETURN_OFFSET) {
        *status = win_typeinfo_resume(process, info);
        return 1;
    }
    if (ip < first || ip - first >= (sizeof(win_typelib_abi) + sizeof(win_typeinfo_abi)) * WIN_THUNK_STRIDE ||
        (ip - first) % WIN_THUNK_STRIDE) return 0;
    unsigned slot = (unsigned)((ip - first) / WIN_THUNK_STRIDE);
    int is_type_info = slot >= sizeof(win_typelib_abi);
    if (is_type_info) slot -= (unsigned)sizeof(win_typelib_abi);
    const uint8_t count = is_type_info ? win_typeinfo_abi[slot] : win_typelib_abi[slot];
    uint64_t args[8], return_ip;
    const uint8_t width = win_word_size(process->emulator);
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, process->emulator->x86.gpr[XXEMUL_X86_RSP], width, &return_ip)) return 1;
    for (uint8_t i = 0u; i < count; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    win_typelib_object *object = win_typelib_at(process, args[0]);
    if (!object || object->info != is_type_info) return 1;
    *status = XXEMUL_STATUS_OK;
    uint32_t result;
    if (is_type_info && slot == 11u) {
        int entered;
        result = (uint32_t)win_typeinfo_begin(process, (ITypeInfo *)object->native, args, return_ip, info, &entered);
        if (entered) return 1;
    } else result = win_typelib_call(process, object, slot, args);
    win_apartment_return_value(process, return_ip, count, result, info);
    return 1;
}


#endif

