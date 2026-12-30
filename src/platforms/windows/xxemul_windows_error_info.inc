/* SPDX-License-Identifier: MIT */

#define WIN_ERROR_INFO_VTABLE_OFFSET UINT64_C(0x8a00)
#define WIN_ERROR_INFO_THUNK_OFFSET UINT64_C(0x8a80)

static const uint8_t win_error_info_abi[] = {3u, 1u, 1u, 2u, 2u, 2u, 2u, 2u};
static const uint8_t win_ierror_info[16] = {0x20,0xb1,0xf2,0x1c,0x7d,0x54,0x1b,0x10,0x8e,0x65,0x08,0x00,0x2b,0x2b,0xd1,0x19};
static const uint8_t win_icreate_error_info[16] = {0x40,0x33,0xf0,0x22,0x7d,0x54,0x1b,0x10,0x8e,0x65,0x08,0x00,0x2b,0x2b,0xd1,0x19};

_Static_assert(WIN_ERROR_INFO_VTABLE_OFFSET + 2u * sizeof(win_error_info_abi) * 8u <= WIN_ERROR_INFO_THUNK_OFFSET &&
                   WIN_ERROR_INFO_THUNK_OFFSET + 2u * sizeof(win_error_info_abi) * WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET,
               "Error information guest COM entrypoints must fit in the reserved runtime gap");
#if defined(_WIN32)
_Static_assert(WIN_STORAGE_THUNK_OFFSET + (sizeof(win_storage_abi) + sizeof(win_stream_abi)) * WIN_THUNK_STRIDE <= WIN_ERROR_INFO_VTABLE_OFFSET,
               "Structured storage entrypoints must be separate from error information");
#endif

static win_error_info *win_error_info_at(xxemul_windows *process, uint64_t address, int creator)
{
    uint8_t width = win_word_size(process->emulator);
    for (size_t i = 0u; address && i < process->error_info_count; ++i) {
        win_error_info *object = &process->error_infos[i];
        if (object->address && address == object->address + (creator ? width : 0u)) return object;
    }
    return NULL;
}

static uint32_t win_error_info_drop(xxemul_windows *process, win_error_info *object)
{
    if (--object->references) return object->references;
    for (size_t i = 0u; i < sizeof(object->strings) / sizeof(*object->strings); ++i) win_bstr_free(process, object->strings[i]);
    win_allocation *entry = win_find_allocation(process, object->address);
    if (entry) win_allocation_release(process, entry);
    memset(object, 0, sizeof(*object));
    return 0u;
}

static void win_error_info_abandon(xxemul_windows *process, win_thread_context *thread)
{
    win_error_info *object = win_error_info_at(process, thread->error_info, 0);
    if (object) (void)win_error_info_drop(process, object);
    thread->error_info = 0u;
}

static xxemul_status win_error_info_create(xxemul_windows *process, uint64_t output, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    if (!output) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_store(process, output, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (process->emulator->arch != XXEMUL_ARCH_X86) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    size_t i;
    for (i = 0u; i < process->error_info_count && process->error_infos[i].address; ++i) {}
    if (i == process->error_info_capacity) {
        size_t capacity = process->error_info_capacity;
        if (capacity > SIZE_MAX / 2u / sizeof(*process->error_infos)) goto out_of_memory;
        capacity = capacity ? capacity * 2u : 8u;
        win_error_info *objects = realloc(process->error_infos, capacity * sizeof(*objects));
        if (!objects) goto out_of_memory;
        process->error_infos = objects;
        process->error_info_capacity = capacity;
    }
    uint64_t address = win_heap_alloc(process, 2u * width);
    if (!address) goto out_of_memory;
    const uint64_t vtable = process->runtime_base + WIN_ERROR_INFO_VTABLE_OFFSET;
    const uint64_t thunks = process->runtime_base + WIN_ERROR_INFO_THUNK_OFFSET;
    for (size_t j = 0u; j < 2u * sizeof(win_error_info_abi); ++j)
        if (!win_store(process, vtable + j * width, width, thunks + j * WIN_THUNK_STRIDE)) goto fault;
    if (!win_store(process, address, width, vtable) ||
        !win_store(process, address + width, width, vtable + sizeof(win_error_info_abi) * width) ||
        !win_store(process, output, width, address + width)) goto fault;
    process->error_infos[i] = (win_error_info){.address = address, .references = 1u};
    if (i == process->error_info_count) ++process->error_info_count;
    return XXEMUL_STATUS_OK;

fault:
    win_allocation_release(process, win_find_allocation(process, address));
    return XXEMUL_STATUS_ADDRESS_FAULT;
out_of_memory:
    *result = 0x8007000eu; /* E_OUTOFMEMORY */
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_error_info_set_string(xxemul_windows *process, uint64_t input, uint64_t *value, uint64_t *result)
{
    uint64_t bstr = 0u;
    if (input) {
        uint64_t length;
        xxemul_status status = win_crt_string_length(process, input, 2u, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        uint64_t allocation = win_heap_alloc(process, length * 2u + 6u);
        if (!allocation) {
            *result = 0x8007000eu;
            return XXEMUL_STATUS_OK;
        }
        bstr = allocation + 4u;
        if (!win_store(process, allocation, 4u, length * 2u) ||
            win_crt_copy(process, bstr, input, length * 2u) != XXEMUL_STATUS_OK || !win_store(process, bstr + length * 2u, 2u, 0u)) {
            win_bstr_free(process, bstr);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    win_bstr_free(process, *value);
    *value = bstr;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_error_info_interface(xxemul_windows *process, win_error_info *object, unsigned method,
                                               int creator, const uint64_t *args, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    if (method == 0u) {
        uint8_t iid[16];
        if (!args[2]) {
            *result = 0x80070057u; /* E_INVALIDARG */
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, args[2], width, 0u) || !win_read(process, args[1], iid, sizeof(iid)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        uint64_t address = object->address + width;
        if (!memcmp(iid, win_ierror_info, sizeof(iid))) address = object->address;
        else if (memcmp(iid, win_icreate_error_info, sizeof(iid)) && memcmp(iid, win_rpc_iunknown, sizeof(iid))) {
            *result = 0x80004002u; /* E_NOINTERFACE */
            return XXEMUL_STATUS_OK;
        }
        if (object->references == UINT32_MAX) {
            *result = 0x8007000eu;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, args[2], width, address)) return XXEMUL_STATUS_ADDRESS_FAULT;
        ++object->references;
    } else if (method == 1u) {
        if (object->references < UINT32_MAX) ++object->references;
        *result = object->references;
    } else if (method == 2u) {
        *result = win_error_info_drop(process, object);
    } else if (!creator && !args[1]) {
        *result = 0x80070057u;
    } else if (method == 3u) {
        uint8_t guid[16];
        if (creator) {
            if (!win_read(process, args[1], guid, sizeof(guid))) return XXEMUL_STATUS_ADDRESS_FAULT;
            memcpy(object->guid, guid, sizeof(guid));
        } else if (!win_write(process, args[1], object->guid, sizeof(object->guid))) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (method == 7u) {
        if (creator) object->help_context = (uint32_t)args[1];
        else if (!win_store(process, args[1], 4u, object->help_context)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (creator) {
        return win_error_info_set_string(process, args[1], &object->strings[method - 4u], result);
    } else {
        if (!win_store(process, args[1], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        uint64_t copy;
        xxemul_status status = win_variant_bstr_copy(process, object->strings[method - 4u], &copy);
        if (status == XXEMUL_STATUS_OUT_OF_MEMORY) {
            *result = 0x8007000eu;
            return XXEMUL_STATUS_OK;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (!win_store(process, args[1], width, copy)) {
            win_bstr_free(process, copy);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    return XXEMUL_STATUS_OK;
}

static int win_error_info_api(xxemul_windows *process, const char *name, const uint64_t *args,
                              uint64_t *result, xxemul_status *status)
{
    if (win_equal(name, "CreateErrorInfo")) {
        *status = win_error_info_create(process, args[0], result);
        return 1;
    }
    int get = win_equal(name, "GetErrorInfo");
    if (!get && !win_equal(name, "SetErrorInfo")) return 0;
    *status = XXEMUL_STATUS_OK;
    if (args[0] || (get && !args[1])) {
        *result = 0x80070057u;
        return 1;
    }
    win_thread_context *thread = &process->threads[process->thread_current];
    if (get) {
        if (!win_store(process, args[1], win_word_size(process->emulator), thread->error_info)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *result = thread->error_info ? 0u : 1u;
        thread->error_info = 0u;
        return 1;
    }
    if (args[1]) {
        win_error_info *object = win_error_info_at(process, args[1], 0);
        if (!object) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        if (object->references == UINT32_MAX) {
            *result = 0x8007000eu;
            return 1;
        }
        ++object->references;
    }
    win_error_info_abandon(process, thread);
    thread->error_info = args[1];
    return 1;
}

static int win_error_info_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    const uint64_t first = process->runtime_base + WIN_ERROR_INFO_THUNK_OFFSET;
    if (ip < first || ip - first >= 2u * sizeof(win_error_info_abi) * WIN_THUNK_STRIDE || (ip - first) % WIN_THUNK_STRIDE) return 0;
    const size_t slot = (size_t)((ip - first) / WIN_THUNK_STRIDE);
    const unsigned method = (unsigned)(slot % sizeof(win_error_info_abi));
    const uint8_t count = win_error_info_abi[method], width = win_word_size(process->emulator);
    uint64_t args[3] = {0}, return_ip, result = 0u;
    xxemul_x86_state *cpu = &process->emulator->x86;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, cpu->gpr[XXEMUL_X86_RSP], width, &return_ip)) return 1;
    for (uint8_t i = 0u; i < count; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    const int creator = slot >= sizeof(win_error_info_abi);
    win_error_info *object = win_error_info_at(process, args[0], creator);
    if (!object) return 1;
    *status = win_error_info_interface(process, object, method, creator, args, &result);
    if (*status != XXEMUL_STATUS_OK) return 1;
    cpu->gpr[XXEMUL_X86_RAX] = result;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u * (count + 1u);
    cpu->ip = return_ip;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = return_ip;
        info->size = 1u;
    }
    return 1;
}
