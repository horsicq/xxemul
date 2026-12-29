/* Host IStream calls keep COM pointers and transfer buffers out of guest memory. */
static int win_storage_stream_span(xxemul_windows *process, uint64_t address, uint64_t size, unsigned write)
{
    return address && win_memory_span(process, address, size) &&
           xxemul_windows_memory_access(process, address, size, write, 0);
}

static HRESULT win_storage_stream_transfer(xxemul_windows *process, IStream *stream, const uint64_t *args, int reading)
{
    const uint64_t guest_buffer = args[1], guest_count = args[3];
    const ULONG requested = (ULONG)args[2];
    ULONG transferred = 0u;
    uint8_t empty = 0u;
    uint8_t *buffer = &empty;
    HRESULT status;

    if (requested > WIN_MAX_IO) return STG_E_INVALIDPARAMETER;
    if ((requested && !win_storage_stream_span(process, guest_buffer, requested, reading ? 1u : 0u)) ||
        (guest_count && !win_storage_stream_span(process, guest_count, 4u, 1u))) return STG_E_INVALIDPOINTER;
    if (!reading && requested) {
        LARGE_INTEGER zero;
        ULARGE_INTEGER position;
        zero.QuadPart = 0;
        status = stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_CUR, &position);
        if (FAILED(status)) return status;
        if (position.QuadPart > WIN_MAX_IO - requested) return STG_E_MEDIUMFULL;
    }
    if (requested) {
        buffer = (uint8_t *)malloc(requested);
        if (!buffer) return E_OUTOFMEMORY;
    }

    if (reading) {
        status = stream->lpVtbl->Read(stream, buffer, requested, &transferred);
    } else if (requested && !win_read(process, guest_buffer, buffer, requested)) {
        status = STG_E_INVALIDPOINTER;
    } else {
        status = stream->lpVtbl->Write(stream, buffer, requested, &transferred);
    }
    if (transferred > requested) {
        transferred = 0u;
        status = E_UNEXPECTED;
    }
    if ((reading && transferred && !win_write(process, guest_buffer, buffer, transferred)) ||
        (guest_count && !win_store(process, guest_count, 4u, transferred))) status = STG_E_INVALIDPOINTER;
    if (requested) free(buffer);
    return status;
}

static HRESULT win_storage_stream_call(xxemul_windows *process, win_storage_object *object, unsigned method, const uint64_t *args)
{
    IStream *stream = (IStream *)object->native;
    switch (method) {
    case 3u: /* Read */
    case 4u: /* Write */
        return win_storage_stream_transfer(process, stream, args, method == 3u);
    case 5u: { /* Seek */
        const DWORD origin = (DWORD)args[2];
        LARGE_INTEGER displacement;
        ULARGE_INTEGER position;
        if (origin > STREAM_SEEK_END) return STG_E_INVALIDFUNCTION;
        if (args[3] && !win_storage_stream_span(process, args[3], 8u, 1u)) return STG_E_INVALIDPOINTER;
        displacement.QuadPart = (LONGLONG)args[1];
        HRESULT status = stream->lpVtbl->Seek(stream, displacement, origin, &position);
        if (SUCCEEDED(status) && args[3] && !win_store(process, args[3], 8u, position.QuadPart))
            return STG_E_INVALIDPOINTER;
        return status;
    }
    case 6u: { /* SetSize */
        ULARGE_INTEGER size;
        size.QuadPart = args[1];
        if (size.QuadPart > WIN_MAX_IO) return STG_E_MEDIUMFULL;
        return stream->lpVtbl->SetSize(stream, size);
    }
    case 8u: /* Commit */
        return stream->lpVtbl->Commit(stream, (DWORD)args[1]);
    case 9u: /* Revert */
        return stream->lpVtbl->Revert(stream);
    case 12u: { /* Stat */
        STATSTG stat = {0};
        if (!args[1]) return STG_E_INVALIDPOINTER;
        HRESULT status = stream->lpVtbl->Stat(stream, &stat, (DWORD)args[2]);
        if (SUCCEEDED(status)) status = win_storage_stat(process, &stat, args[1]);
        CoTaskMemFree(stat.pwcsName);
        return status;
    }
    case 13u: { /* Clone */
        IStream *clone = NULL;
        const uint8_t width = win_word_size(process->emulator);
        if (!win_storage_stream_span(process, args[1], width, 1u) || !win_store(process, args[1], width, 0u))
            return STG_E_INVALIDPOINTER;
        HRESULT status = stream->lpVtbl->Clone(stream, &clone);
        if (FAILED(status)) {
            if (clone) clone->lpVtbl->Release(clone);
            return status;
        }
        if (!clone) return E_UNEXPECTED;
        return win_storage_publish(process, clone, 1, args[1], object->file);
    }
    default:
        return E_NOTIMPL;
    }
}
