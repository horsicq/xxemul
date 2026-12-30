/* SPDX-License-Identifier: MIT */

static win_allocation *win_storage_memory_block(xxemul_windows *process, uint64_t handle)
{
    win_allocation *allocation = win_global_block(process, handle);
    return allocation && !allocation->virtual_memory && allocation->heap_owner == 0x400u ? allocation : NULL;
}

static void win_storage_memory_release(xxemul_windows *process, win_storage_memory *memory)
{
    if (--memory->references) return;
    if (memory->marshal_token) win_apartment_stream_released(process, memory->marshal_token);
    win_allocation *allocation = memory->owns ? win_storage_memory_block(process, memory->handle) : NULL;
    if (allocation) win_global_release(process, allocation);
    free(memory);
}

static HRESULT win_storage_create_memory(xxemul_windows *process, const uint64_t *args)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t output = args[2], handle = args[0];
    if (!output) return E_INVALIDARG;
    if (!win_storage_stream_span(process, output, width, 1u) || !win_store(process, output, width, 0u)) return STG_E_INVALIDPOINTER;
    if (handle && !win_storage_memory_block(process, handle)) return E_INVALIDARG;
    win_storage_memory *memory = calloc(1u, sizeof(*memory));
    if (!memory) return E_OUTOFMEMORY;
    if (!handle) {
        handle = win_global_alloc(process, 0u, 2u);
        if (!handle) {
            free(memory);
            return E_OUTOFMEMORY;
        }
    }
    memory->handle = handle;
    memory->references = 1u;
    HRESULT status = win_storage_publish_memory(process, memory, 0u, output);
    memory->owns = SUCCEEDED(status) ? args[1] != 0u : !args[0];
    win_storage_memory_release(process, memory);
    return status;
}

static HRESULT win_storage_memory_resize(xxemul_windows *process, win_storage_memory *memory, uint64_t size)
{
    if (size > WIN_MAX_IO) return STG_E_MEDIUMFULL;
    win_allocation *allocation = win_storage_memory_block(process, memory->handle);
    if (!allocation) return STG_E_INVALIDHANDLE;
    const uint64_t old_size = allocation->size;
    if (size <= old_size) {
        allocation->size = size;
        return S_OK;
    }
    if (size <= allocation->capacity) {
        if (win_crt_fill(process, allocation->address + old_size, 0u, size - old_size) != XXEMUL_STATUS_OK) return STG_E_INVALIDPOINTER;
        allocation->size = size;
        return S_OK;
    }
    uint64_t replacement = win_heap_alloc(process, size);
    if (!replacement) return STG_E_MEDIUMFULL;
    if (win_crt_copy(process, replacement, allocation->address, old_size) != XXEMUL_STATUS_OK ||
        win_crt_fill(process, replacement + old_size, 0u, size - old_size) != XXEMUL_STATUS_OK) {
        win_allocation_release(process, win_find_allocation(process, replacement));
        return STG_E_INVALIDPOINTER;
    }
    memory->handle = win_global_replace(process, allocation, replacement);
    return S_OK;
}

static HRESULT win_storage_memory_transfer(xxemul_windows *process, win_storage_object *object, const uint64_t *args, int reading)
{
    const uint64_t buffer = args[1], requested = (uint32_t)args[2], count = args[3];
    const uint64_t position = object->position;
    win_allocation *allocation = win_storage_memory_block(process, object->memory->handle);
    if (!allocation) return STG_E_INVALIDHANDLE;
    if (requested > WIN_MAX_IO) return STG_E_INVALIDPARAMETER;
    if ((requested && !win_storage_stream_span(process, buffer, requested, reading ? 1u : 0u)) ||
        (count && !win_storage_stream_span(process, count, 4u, 1u))) return STG_E_INVALIDPOINTER;

    uint64_t transferred = requested;
    if (reading) {
        uint64_t available = position < allocation->size ? allocation->size - position : 0u;
        if (transferred > available) transferred = available;
        if (transferred && win_crt_copy(process, buffer, allocation->address + position, transferred) != XXEMUL_STATUS_OK)
            return STG_E_INVALIDPOINTER;
    } else {
        if (position > WIN_MAX_IO - requested) return STG_E_MEDIUMFULL;
        if (position + requested > allocation->size) {
            HRESULT status = win_storage_memory_resize(process, object->memory, position + requested);
            if (FAILED(status)) return status;
            allocation = win_storage_memory_block(process, object->memory->handle);
        }
        if (requested && win_crt_copy(process, allocation->address + position, buffer, requested) != XXEMUL_STATUS_OK)
            return STG_E_INVALIDPOINTER;
    }
    if (count && !win_store(process, count, 4u, transferred)) return STG_E_INVALIDPOINTER;
    object->position = position + transferred;
    return S_OK;
}

static HRESULT win_storage_memory_seek(xxemul_windows *process, win_storage_object *object, const uint64_t *args)
{
    int64_t origin = 0;
    HRESULT status = S_OK;
    if ((uint32_t)args[2] == STREAM_SEEK_CUR) origin = (int64_t)object->position;
    else if ((uint32_t)args[2] == STREAM_SEEK_END) {
        win_allocation *allocation = win_storage_memory_block(process, object->memory->handle);
        if (!allocation) return STG_E_INVALIDHANDLE;
        origin = (int64_t)allocation->size;
    } else if ((uint32_t)args[2] != STREAM_SEEK_SET) status = STG_E_SEEKERROR;

    /* The Windows HGLOBAL implementation uses the signed low DWORD, even on x64. */
    const int64_t sought = origin + (int32_t)args[1];
    if (sought < 0 || sought > UINT32_MAX) status = STG_E_SEEKERROR;
    const uint64_t position = SUCCEEDED(status) ? (uint64_t)sought : object->position;
    if (args[3] && (!win_storage_stream_span(process, args[3], 8u, 1u) || !win_store(process, args[3], 8u, position)))
        return STG_E_INVALIDPOINTER;
    object->position = position;
    return status;
}

static HRESULT win_storage_memory_call(xxemul_windows *process, win_storage_object *object, unsigned method, const uint64_t *args)
{
    switch (method) {
    case 3u: /* Read */
    case 4u: /* Write */
        return win_storage_memory_transfer(process, object, args, method == 3u);
    case 5u: /* Seek */
        return win_storage_memory_seek(process, object, args);
    case 6u: /* SetSize */
        return win_storage_memory_resize(process, object->memory, args[1]);
    case 8u: /* Commit */
    case 9u: /* Revert */
        return S_OK; /* Memory stream writes take effect immediately. */
    case 10u: /* LockRegion */
    case 11u: /* UnlockRegion */
        return STG_E_INVALIDFUNCTION;
    case 12u: { /* Stat */
        win_allocation *allocation = win_storage_memory_block(process, object->memory->handle);
        if (!args[1]) return STG_E_INVALIDPOINTER;
        if (!allocation) return STG_E_INVALIDHANDLE;
        STATSTG stat = {0};
        stat.type = STGTY_STREAM;
        stat.cbSize.QuadPart = allocation->size;
        return win_storage_stat(process, &stat, args[1]);
    }
    case 13u: { /* Clone */
        uint8_t width = win_word_size(process->emulator);
        if (!win_storage_stream_span(process, args[1], width, 1u) || !win_store(process, args[1], width, 0u)) return STG_E_INVALIDPOINTER;
        return win_storage_publish_memory(process, object->memory, object->position, args[1]);
    }
    default:
        return E_NOTIMPL;
    }
}
