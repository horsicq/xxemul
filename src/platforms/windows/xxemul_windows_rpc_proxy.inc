/* SPDX-License-Identifier: MIT */

static const uint8_t win_rpc_iunknown[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_rpc_ips_factory[16] = {0xd0, 0x69, 0xf5, 0xd5, 0x3b, 0x59, 0x1a, 0x10, 0xb5, 0x69, 0x08, 0, 0x2b, 0x2d, 0xbf, 0x7a};
static const uint8_t win_rpc_method_args[] = {3u, 1u, 1u, 5u, 4u};

_Static_assert(WIN_RPC_PROXY_THUNK_OFFSET >= WIN_RPC_PROXY_VTABLE_OFFSET + sizeof(win_rpc_method_args) * 8u &&
                   WIN_RPC_PROXY_THUNK_OFFSET + sizeof(win_rpc_method_args) * WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET,
               "RPC proxy factory callback slots must fit in the reserved runtime gap");

static int win_rpc_proxy_live(xxemul_windows *process, const win_rpc_proxy_factory *factory)
{
    if (!factory->address) return 0;
    if (!factory->module) return 1;
    win_module *module = win_dll_at(process, factory->module);
    return module && module->generation == factory->generation;
}

static win_rpc_proxy_factory *win_rpc_proxy_at(xxemul_windows *process, uint64_t address)
{
    for (size_t i = 0u; i < WIN_RPC_PROXY_FACTORIES; ++i) {
        win_rpc_proxy_factory *factory = &process->rpc_proxy_factories[i];
        if (factory->address == address && win_rpc_proxy_live(process, factory)) return factory;
    }
    return NULL;
}

static int win_rpc_proxy_ref(xxemul_windows *process, uint64_t address, int add, uint32_t *count)
{
    win_rpc_proxy_factory *factory = win_rpc_proxy_at(process, address);
    uint8_t width = win_word_size(process->emulator);
    uint64_t vtable;
    if (!factory || !win_load(process, address, width, &vtable) || vtable != process->runtime_base + WIN_RPC_PROXY_VTABLE_OFFSET) return 0;
    if ((add && factory->references == UINT32_MAX) || (!add && !factory->references)) return 0;
    uint32_t references = add ? factory->references + 1u : factory->references - 1u;
    if (!win_store(process, address + width, 4u, references)) return 0;
    factory->references = references;
    if (count) *count = references;
    return 1;
}

static uint32_t win_rpc_proxy_query(xxemul_windows *process, uint64_t address, const uint8_t iid[16], uint64_t *object)
{
    *object = 0u;
    if (memcmp(iid, win_rpc_iunknown, 16u) && memcmp(iid, win_rpc_ips_factory, 16u)) return 0x80004002u; /* E_NOINTERFACE */
    if (!win_rpc_proxy_ref(process, address, 1, NULL)) return 0x80004003u; /* E_POINTER */
    *object = address;
    return 0u;
}

/* Read the registered guest MIDL tables without running metadata callbacks. */
static xxemul_status win_rpc_find_stub(xxemul_windows *process, uint64_t list, const uint8_t iid[16], uint64_t *entry, uint64_t *base_iid)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t id[16];
    uint64_t remaining = 4096u;
    *entry = 0u;
    if (base_iid) *base_iid = 0u;
    if (!list) return XXEMUL_STATUS_OK;
    for (unsigned i = 0u; i < 128u; ++i) {
        uint64_t file, count, stubs, offset = i * width;
        if (list > UINT64_MAX - offset || !win_load(process, list + offset, width, &file)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!file) return XXEMUL_STATUS_OK;
        if (file > UINT64_MAX - 5u * width || !win_load(process, file + 5u * width, 2u, &count) ||
            !win_load(process, file + width, width, &stubs)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (count > remaining) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        remaining -= count;
        if (count && !stubs) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (unsigned j = 0u; j < count; ++j) {
            uint64_t stub, stub_iid;
            offset = j * width;
            if (stubs > UINT64_MAX - offset || !win_load(process, stubs + offset, width, &stub) ||
                !stub || !win_load(process, stub, width, &stub_iid) || !stub_iid || !win_read(process, stub_iid, id, sizeof(id)))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!memcmp(id, iid, sizeof(id))) {
                if (base_iid) {
                    uint64_t delegated;
                    if (!win_load(process, file + 3u * width, width, &delegated) ||
                        (delegated && (delegated > UINT64_MAX - offset || !win_load(process, delegated + offset, width, base_iid))))
                        return XXEMUL_STATUS_ADDRESS_FAULT;
                }
                *entry = stub;
                return XXEMUL_STATUS_OK;
            }
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* A proxy DLL may use the interface ID itself as the proxy class ID. */
static xxemul_status win_rpc_proxy_find_class(xxemul_windows *process, const uint64_t *args, const uint8_t class_id[16], int *found)
{
    uint8_t id[16];
    *found = 0;
    if (args[4]) {
        if (!win_read(process, args[4], id, sizeof(id))) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!memcmp(id, class_id, sizeof(id))) {
            *found = 1;
            return XXEMUL_STATUS_OK;
        }
    }
    uint64_t entry;
    xxemul_status status = win_rpc_find_stub(process, args[3], class_id, &entry, NULL);
    *found = entry != 0u;
    return status;
}

static xxemul_status win_rpc_proxy_create(xxemul_windows *process, uint64_t object, uint64_t list, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t vtable = process->runtime_base + WIN_RPC_PROXY_VTABLE_OFFSET;
    uint64_t thunks = process->runtime_base + WIN_RPC_PROXY_THUNK_OFFSET;
    uint64_t module_base = 0u;
    uint32_t generation = 0u;
    if (!object || !xxemul_windows_memory_access(process, object, (size_t)width * 3u, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0u; i < process->module_count; ++i) {
        win_module *module = &process->modules[i];
        if (module->live && module->real && object >= module->base && object - module->base < module->image_size) {
            module_base = module->base;
            generation = module->generation;
            break;
        }
    }
    for (size_t i = 0u; i < WIN_RPC_PROXY_FACTORIES; ++i) {
        win_rpc_proxy_factory *factory = &process->rpc_proxy_factories[i];
        if (win_rpc_proxy_live(process, factory)) continue;
        for (size_t method = 0u; method < sizeof(win_rpc_method_args); ++method)
            if (!win_store(process, vtable + method * width, width, thunks + method * WIN_THUNK_STRIDE)) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* CStdPSFactoryBuffer begins with its vtable, a LONG reference
         * count, pointer-aligned padding, and the proxy file table. */
        if (!win_store(process, object + 2u * width, width, list) || !win_store(process, object + width, 4u, 0u) ||
            !win_store(process, object, width, vtable)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *factory = (win_rpc_proxy_factory){object, list, module_base, generation, 0u};
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    *result = 0x8007000eu; /* E_OUTOFMEMORY */
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_rpc_proxy_class_query(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t class_id[16], iid[16];
    uint8_t width = win_word_size(process->emulator);
    win_rpc_proxy_factory *factory;
    int found;
    *result = 0x80004003u; /* E_POINTER */
    if (!args[2]) return XXEMUL_STATUS_OK;
    if (!win_store(process, args[2], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!args[0] || !args[1] || !args[5]) return XXEMUL_STATUS_OK;
    if (!win_read(process, args[0], class_id, sizeof(class_id)) || !win_read(process, args[1], iid, sizeof(iid))) return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status status = win_rpc_proxy_find_class(process, args, class_id, &found);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!found) {
        *result = 0x80040111u; /* CLASS_E_CLASSNOTAVAILABLE */
        return XXEMUL_STATUS_OK;
    }
    if (memcmp(iid, win_rpc_iunknown, sizeof(iid)) && memcmp(iid, win_rpc_ips_factory, sizeof(iid))) {
        *result = 0x80004002u; /* E_NOINTERFACE */
        return XXEMUL_STATUS_OK;
    }
    if (process->emulator->arch != XXEMUL_ARCH_X86) {
        *result = 0x80004001u; /* E_NOTIMPL */
        return XXEMUL_STATUS_OK;
    }
    factory = win_rpc_proxy_at(process, args[5]);
    if (!factory) {
        status = win_rpc_proxy_create(process, args[5], args[3], result);
        if (status != XXEMUL_STATUS_OK || *result) return status;
    } else if (factory->list != args[3]) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    uint64_t object;
    *result = win_rpc_proxy_query(process, args[5], iid, &object);
    if (!*result && !win_store(process, args[2], width, object)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static int win_rpc_proxy_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    uint64_t first = process->runtime_base + WIN_RPC_PROXY_THUNK_OFFSET;
    if (ip < first || ip - first >= sizeof(win_rpc_method_args) * WIN_THUNK_STRIDE || (ip - first) % WIN_THUNK_STRIDE) return 0;
    size_t index = (size_t)(ip - first) / WIN_THUNK_STRIDE;
    uint8_t width = win_word_size(process->emulator), count = win_rpc_method_args[index];
    uint64_t args[5], return_address;
    xxemul_x86_state *cpu = &process->emulator->x86;
    uint32_t result = 0u;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, cpu->gpr[XXEMUL_X86_RSP], width, &return_address)) return 1;
    for (uint8_t i = 0u; i < count; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    if (!win_rpc_proxy_at(process, args[0])) return 1;
    if (index == 0u) {
        uint8_t iid[16];
        if (!args[1] || !args[2]) result = 0x80004003u;
        else {
            uint64_t object;
            if (!win_store(process, args[2], width, 0u) || !win_read(process, args[1], iid, sizeof(iid))) return 1;
            result = win_rpc_proxy_query(process, args[0], iid, &object);
            if (!result && !win_store(process, args[2], width, object)) return 1;
        }
    } else if (index <= 2u) {
        if (!win_rpc_proxy_ref(process, args[0], index == 1u, &result)) return 1;
    } else {
        /* The guest can register and reference the factory. NDR channel
         * proxy and stub creation require a callable RPC transport. */
        if (!args[3] || (index == 3u && !args[4])) result = 0x80004003u;
        else {
            if (!win_store(process, args[3], width, 0u) || (index == 3u && !win_store(process, args[4], width, 0u))) return 1;
            result = 0x80004001u;
        }
    }
    cpu->ip = return_address;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u * (count + 1u);
    cpu->gpr[XXEMUL_X86_RAX] = result;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = return_address;
        info->size = 1u;
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}
