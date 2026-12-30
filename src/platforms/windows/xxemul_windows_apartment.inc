/* SPDX-License-Identifier: MIT */

#if defined(_WIN32)

#define WIN_APARTMENT_PACKET_BYTES 32u
#define WIN_APARTMENT_SCRATCH_BYTES 256u
#define WIN_RPC_E_DISCONNECTED UINT32_C(0x80010108)

enum win_apartment_kind { WIN_APARTMENT_MARSHAL = 1, WIN_APARTMENT_INVOKE, WIN_APARTMENT_QUERY, WIN_APARTMENT_RELEASE };
enum win_apartment_phase { WIN_APARTMENT_SOURCE_QUERY = 1, WIN_APARTMENT_INPUT_RETAIN,
                           WIN_APARTMENT_SOURCE_INVOKE, WIN_APARTMENT_PROXY_QUERY,
                           WIN_APARTMENT_DROP, WIN_APARTMENT_INPUT_DROP };

_Static_assert(WIN_APARTMENT_PROXY_THUNK_OFFSET >= WIN_LOCALE_ENUM_RETURN_OFFSET + WIN_THUNK_STRIDE &&
               WIN_APARTMENT_PROXY_THUNK_OFFSET + WIN_RPC_GUEST_METHODS * WIN_THUNK_STRIDE == WIN_APARTMENT_RETURN_OFFSET &&
               WIN_APARTMENT_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET,
               "Apartment proxy entrypoints must fit in the reserved runtime gap");

static win_apartment_state *win_apartment_get(xxemul_windows *process)
{
    if (!process->apartment) process->apartment = calloc(1u, sizeof(*process->apartment));
    return process->apartment;
}

static void win_apartment_free_guest(xxemul_windows *process, uint64_t address)
{
    win_allocation *entry = win_find_allocation(process, address);
    if (entry) win_allocation_release(process, entry);
}

static win_apartment_proxy *win_apartment_find_proxy(xxemul_windows *process, uint64_t address)
{
    win_apartment_state *state = process->apartment;
    if (!state || !address) return NULL;
    for (size_t i = 0u; i < state->proxy_count; ++i)
        if (state->proxies[i].address == address) return &state->proxies[i];
    return NULL;
}

static int win_apartment_vtable(xxemul_windows *process, win_apartment_state *state)
{
    if (state->vtable) return 1;
    uint8_t width = win_word_size(process->emulator);
    uint64_t table = win_heap_alloc(process, WIN_RPC_GUEST_METHODS * width);
    if (!table) return 0;
    for (size_t i = 0u; i < WIN_RPC_GUEST_METHODS; ++i) {
        if (!win_store(process, table + i * width, width,
                       process->runtime_base + WIN_APARTMENT_PROXY_THUNK_OFFSET + i * WIN_THUNK_STRIDE)) {
            win_apartment_free_guest(process, table);
            return 0;
        }
    }
    state->vtable = table;
    return 1;
}

/* A published proxy takes ownership of an interface reference acquired in its apartment. */
static uint32_t win_apartment_make_proxy(xxemul_windows *process, uint32_t owner, uint32_t client, uint64_t object,
                                         const uint8_t iid[16], uint64_t identity, uint64_t *address)
{
    *address = 0u;
    if (!object) return 0u;
    win_apartment_state *state = win_apartment_get(process);
    if (!state || !win_apartment_vtable(process, state)) return 0x8007000eu;
    win_rpc_guest_abi *profile = malloc(sizeof(*profile));
    if (!profile) return 0x8007000eu;
    if (!win_rpc_guest_profile(process, iid, profile)) {
        free(profile);
        return 0x80004002u;
    }
    size_t i;
    for (i = 0u; i < state->proxy_count && state->proxies[i].address; ++i) {}
    if (i == state->proxy_capacity) {
        size_t capacity = state->proxy_capacity;
        if (capacity > SIZE_MAX / 2u / sizeof(*state->proxies)) goto out_of_memory;
        capacity = capacity ? capacity * 2u : 16u;
        win_apartment_proxy *new_proxies = realloc(state->proxies, capacity * sizeof(*new_proxies));
        if (!new_proxies) goto out_of_memory;
        state->proxies = new_proxies;
        state->proxy_capacity = capacity;
    }
    win_apartment_proxy *base = win_apartment_find_proxy(process, identity);
    if (identity && (!base || base->references == UINT32_MAX)) goto out_of_memory;
    uint8_t width = win_word_size(process->emulator);
    uint64_t proxy = win_heap_alloc(process, width);
    if (!proxy) goto out_of_memory;
    if (!win_store(process, proxy, width, state->vtable)) {
        win_apartment_free_guest(process, proxy);
        goto out_of_memory;
    }
    if (base) ++base->references;
    state->proxies[i] = (win_apartment_proxy){.address = proxy, .object = object, .identity = identity,
        .owner = owner, .client = client, .references = 1u, .profile = profile};
    memcpy(state->proxies[i].iid, iid, 16u);
    if (i == state->proxy_count) ++state->proxy_count;
    *address = proxy;
    return 0u;

out_of_memory:
    free(profile);
    return 0x8007000eu;
}

static win_apartment_call *win_apartment_allocate_call(xxemul_windows *process, unsigned kind, int scratch)
{
    win_apartment_state *state = win_apartment_get(process);
    if (!state || state->closing) return NULL;
    for (size_t i = 0u; i < WIN_APARTMENT_CALLS; ++i) {
        win_apartment_call *call = &state->calls[i];
        if (call->kind) continue;
        memset(call, 0, sizeof(*call));
        if (scratch) {
            call->scratch = win_heap_alloc(process, WIN_APARTMENT_SCRATCH_BYTES);
            if (!call->scratch) return NULL;
        }
        call->kind = (uint8_t)kind;
        return call;
    }
    return NULL;
}

static void win_apartment_clear_call(xxemul_windows *process, win_apartment_call *call)
{
    win_apartment_free_guest(process, call->scratch);
    win_apartment_free_guest(process, call->dispatch_copy);
    memset(call, 0, sizeof(*call));
}

static void win_apartment_set_callback(win_apartment_call *call, unsigned phase, uint32_t owner, unsigned slot,
                                       const uint64_t *arguments, size_t count)
{
    call->phase = (uint8_t)phase;
    call->callback_owner = owner;
    call->callback_slot = (uint8_t)slot;
    call->callback_count = (uint8_t)count;
    memcpy(call->callback_args, arguments, count * sizeof(*arguments));
}

static void win_apartment_queue_release(xxemul_windows *process, uint32_t owner, uint64_t object)
{
    if (!object || win_window_thread_slot(process, owner) == WIN_MAX_THREADS) return;
    win_apartment_call *release = win_apartment_allocate_call(process, WIN_APARTMENT_RELEASE, 0);
    if (!release) return;
    win_apartment_set_callback(release, WIN_APARTMENT_DROP, owner, 2u, &object, 1u);
    release->queued = 1u;
}

static void win_apartment_remove_proxy(xxemul_windows *process, win_apartment_proxy *proxy)
{
    const uint64_t identity = proxy->identity;
    win_apartment_free_guest(process, proxy->address);
    free(proxy->profile);
    memset(proxy, 0, sizeof(*proxy));
    win_apartment_proxy *base = win_apartment_find_proxy(process, identity);
    if (base && !--base->references) {
        win_apartment_queue_release(process, base->owner, base->object);
        win_apartment_remove_proxy(process, base);
    }
}

static void win_apartment_packet_bytes(const win_apartment_packet *packet, uint8_t bytes[WIN_APARTMENT_PACKET_BYTES])
{
    memcpy(bytes, "XCMA\1\0\0\0", 8u);
    win_put64(bytes + 8u, packet->token);
    memcpy(bytes + 16u, packet->iid, 16u);
}

static win_apartment_packet *win_apartment_get_packet(xxemul_windows *process, uint64_t token)
{
    win_apartment_state *state = process->apartment;
    if (!state || !token) return NULL;
    for (size_t i = 0u; i < state->packet_count; ++i)
        if (state->packets[i].token == token) return &state->packets[i];
    return NULL;
}

static void win_apartment_stream_released(xxemul_windows *process, uint64_t token)
{
    win_apartment_packet *packet = win_apartment_get_packet(process, token);
    if (!packet) return;
    win_apartment_queue_release(process, packet->owner, packet->object);
    memset(packet, 0, sizeof(*packet));
}

static uint32_t win_apartment_make_stream(xxemul_windows *process, const win_apartment_call *call, uint64_t object)
{
    win_apartment_state *state = process->apartment;
    if (state->next_token == UINT64_MAX) return 0x8007000eu;
    size_t i;
    for (i = 0u; i < state->packet_count && state->packets[i].token; ++i) {}
    if (i == state->packet_capacity) {
        size_t capacity = state->packet_capacity;
        if (capacity > SIZE_MAX / 2u / sizeof(*state->packets)) return 0x8007000eu;
        capacity = capacity ? capacity * 2u : 8u;
        win_apartment_packet *packets = realloc(state->packets, capacity * sizeof(*packets));
        if (!packets) return 0x8007000eu;
        state->packets = packets;
        state->packet_capacity = capacity;
    }
    win_storage_memory *memory = calloc(1u, sizeof(*memory));
    if (!memory) return 0x8007000eu;
    memory->handle = win_heap_alloc(process, WIN_APARTMENT_PACKET_BYTES);
    if (!memory->handle) {
        free(memory);
        return 0x8007000eu;
    }
    win_apartment_packet packet = {.token = ++state->next_token, .object = object, .owner = call->caller};
    memcpy(packet.iid, call->iid, sizeof(packet.iid));
    uint8_t bytes[WIN_APARTMENT_PACKET_BYTES];
    win_apartment_packet_bytes(&packet, bytes);
    memory->references = 1u;
    memory->owns = 1u;
    uint32_t hr = 0x80004003u;
    if (win_write(process, memory->handle, bytes, sizeof(bytes)))
        hr = (uint32_t)win_storage_publish_memory(process, memory, 0u, call->output);
    if (!hr) {
        memory->marshal_token = packet.token;
        state->packets[i] = packet;
        if (i == state->packet_count) ++state->packet_count;
    }
    win_storage_memory_release(process, memory);
    return hr;
}

static uint32_t win_apartment_unmarshal(xxemul_windows *process, const uint64_t *args)
{
    const uint8_t width = win_word_size(process->emulator);
    win_storage_object *stream = win_storage_at(process, args[0], 1);
    uint32_t hr = 0x80070057u;
    uint64_t proxy = 0u;
    uint8_t iid[16];
    if (!stream) return hr;
    if (!args[2] || !win_store(process, args[2], width, 0u) || !args[1] || !win_read(process, args[1], iid, sizeof(iid)))
        goto consume;
    const win_thread_context *thread = &process->threads[process->thread_current];
    if (!thread->com_references) {
        hr = 0x800401f0u; /* CO_E_NOTINITIALIZED */
        goto consume;
    }
    win_apartment_packet *packet = stream->memory ? win_apartment_get_packet(process, stream->memory->marshal_token) : NULL;
    if (!packet) goto consume;
    uint8_t actual[WIN_APARTMENT_PACKET_BYTES], expected[WIN_APARTMENT_PACKET_BYTES];
    win_allocation *block = win_find_allocation(process, stream->memory->handle);
    win_apartment_packet_bytes(packet, expected);
    if (!block || block->size != sizeof(actual) || stream->position ||
        !win_read(process, stream->memory->handle, actual, sizeof(actual)) || memcmp(actual, expected, sizeof(actual))) {
        hr = 0x8001000fu; /* RPC_E_INVALID_DATA */
    } else if (memcmp(packet->iid, iid, sizeof(iid)) && memcmp(win_rpc_iunknown, iid, sizeof(iid))) {
        hr = 0x80004002u;
    } else if (win_window_thread_slot(process, packet->owner) == WIN_MAX_THREADS) {
        hr = WIN_RPC_E_DISCONNECTED;
    } else {
        hr = win_apartment_make_proxy(process, packet->owner, thread->id, packet->object, packet->iid, 0u, &proxy);
    }
    if (!hr) {
        stream->memory->marshal_token = 0u;
        memset(packet, 0, sizeof(*packet));
        if (!win_store(process, args[2], width, proxy)) hr = 0x80004003u;
    } else {
        stream->memory->marshal_token = 0u;
        win_apartment_stream_released(process, packet->token);
    }

consume: {
        const uint64_t release_args[] = {args[0]};
        (void)win_storage_interface(process, stream, 2u, release_args);
    }
    return hr;
}

static void win_apartment_return_value(xxemul_windows *process, uint64_t return_ip, unsigned count,
                                       uint64_t result, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = return_ip;
        info->size = 1u;
    }
    cpu->gpr[XXEMUL_X86_RAX] = (uint32_t)result;
    cpu->gpr[XXEMUL_X86_RSP] += win_word_size(process->emulator) == 8u ? 8u : 4u * (count + 1u);
    cpu->ip = return_ip;
}

static xxemul_status win_apartment_finish(xxemul_windows *process, win_apartment_call *call,
                                        uint32_t result, xxemul_step_info *info)
{
    const unsigned caller_slot = win_window_thread_slot(process, call->caller);
    const int parked = call->parked;
    win_apartment_proxy *held = win_apartment_find_proxy(process, call->held_proxy);
    if (held && !--held->references) {
        win_apartment_queue_release(process, held->owner, held->object);
        win_apartment_remove_proxy(process, held);
    }
    if (caller_slot == process->thread_current) {
        if (parked) {
            win_thread_context *caller = &process->threads[caller_slot];
            if (caller->blocked == WIN_APARTMENT_WAIT_STATE) caller->blocked = 0u;
            process->emulator->x86.gpr[XXEMUL_X86_RAX] = result;
            if (info) info->next_address = process->emulator->x86.ip;
        } else win_apartment_return_value(process, call->return_ip, call->caller_count, result, info);
        win_apartment_clear_call(process, call);
        return XXEMUL_STATUS_OK;
    }
    if (caller_slot != WIN_MAX_THREADS) {
        win_thread_context *caller = &process->threads[caller_slot];
        if (caller->blocked == WIN_APARTMENT_WAIT_STATE) {
            caller->cpu.gpr[XXEMUL_X86_RAX] = result;
            caller->blocked = 0u;
        }
    }
    win_apartment_clear_call(process, call);
    return win_thread_yield(process, info);
}

static void win_apartment_save_pump(xxemul_windows *process, win_apartment_call *call)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    call->saved = process->emulator->x86;
    call->saved_control = process->emulator->x87_control;
    call->saved_mxcsr = process->emulator->x86_mxcsr;
    call->saved_frame = thread->apartment_frame;
    call->saved_blocked = thread->blocked;
    call->saved_deadline = thread->deadline;
    call->saved_wait_count = thread->wait_count;
    call->saved_wait_all = thread->wait_all;
    call->saved_wait_messages = thread->wait_messages;
    call->saved_message_mask = thread->wait_message_mask;
    memcpy(call->saved_handles, thread->wait_handles, sizeof(call->saved_handles));
    thread->apartment_frame = (uint16_t)(call - process->apartment->calls + 1u);
    thread->blocked = 0u;
}

static void win_apartment_restore_pump(xxemul_windows *process, const win_apartment_call *call)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    process->emulator->x86 = call->saved;
    process->emulator->x87_control = call->saved_control;
    process->emulator->x86_mxcsr = call->saved_mxcsr;
    thread->apartment_frame = call->saved_frame;
    thread->blocked = call->saved_blocked;
    thread->deadline = call->saved_deadline;
    thread->wait_count = call->saved_wait_count;
    thread->wait_all = call->saved_wait_all;
    thread->wait_messages = call->saved_wait_messages;
    thread->wait_message_mask = call->saved_message_mask;
    memcpy(thread->wait_handles, call->saved_handles, sizeof(thread->wait_handles));
}

static int win_apartment_start_callback(xxemul_windows *process, win_apartment_call *call, xxemul_step_info *info)
{
    const uint8_t width = win_word_size(process->emulator), count = call->callback_count;
    const uint64_t outer = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    const uint64_t frame_size = width == 8u ? 40u + (count > 4u ? (count - 4u) * 8u : 0u) : 4u * (count + 1u);
    if (!count || count > WIN_RPC_GUEST_ARGUMENTS || outer < frame_size + 32u) return 0;
    uint64_t vtable, entry;
    if (!win_load(process, call->callback_args[0], width, &vtable) || !vtable ||
        vtable > UINT64_MAX - call->callback_slot * width ||
        !win_load(process, vtable + call->callback_slot * width, width, &entry) || !entry ||
        !xxemul_windows_memory_access(process, entry, 1u, 8u, 0)) return 0;
    const uint64_t base = width == 8u ? ((outer - frame_size) & ~UINT64_C(15)) - 8u : outer - frame_size;
    if (!xxemul_windows_memory_access(process, base, frame_size, 1u, 0) ||
        !win_store(process, base, width, process->runtime_base + WIN_APARTMENT_RETURN_OFFSET)) return 0;
    for (unsigned i = width == 8u ? 4u : 0u; i < count; ++i) {
        uint64_t destination = base + (width == 8u ? 40u + (i - 4u) * 8u : 4u + i * 4u);
        if (!win_store(process, destination, width, call->callback_args[i])) return 0;
    }
    win_apartment_save_pump(process, call);
    call->call_sp = base;
    call->queued = 0u;
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (width == 8u) {
        static const unsigned registers[] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
        for (unsigned i = 0u; i < count && i < 4u; ++i) cpu->gpr[registers[i]] = call->callback_args[i];
        if (call->phase == WIN_APARTMENT_SOURCE_INVOKE) memcpy(cpu->xmm, call->xmm, sizeof(call->xmm));
    }
    cpu->gpr[XXEMUL_X86_RSP] = base;
    cpu->ip = entry;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = call->saved.ip;
        info->next_address = entry;
        info->size = 1u;
    }
    return 1;
}

static xxemul_status win_apartment_park_for_call(xxemul_windows *process, win_apartment_call *call, xxemul_step_info *info)
{
    if (!call->parked && call->caller) {
        win_apartment_return_value(process, call->return_ip, call->caller_count, 0u, info);
        win_thread_context *thread = &process->threads[process->thread_current];
        thread->blocked = WIN_APARTMENT_WAIT_STATE;
        thread->deadline = UINT64_MAX;
        call->parked = 1u;
    }
    call->queued = 1u;
    return win_thread_yield(process, info);
}

static xxemul_status win_apartment_cleanup_inputs(xxemul_windows *process, win_apartment_call *call, xxemul_step_info *info)
{
    for (size_t i = 0u; i < call->interface_count; ++i) {
        win_apartment_proxy *proxy = win_apartment_find_proxy(process, call->interfaces[i].proxy);
        call->interfaces[i].proxy = 0u;
        if (!proxy || --proxy->references) continue;
        const uint64_t object = proxy->object;
        const uint32_t owner = proxy->owner;
        win_apartment_remove_proxy(process, proxy);
        if (object && win_window_thread_slot(process, owner) != WIN_MAX_THREADS) {
            win_apartment_set_callback(call, WIN_APARTMENT_INPUT_DROP, owner, 2u, &object, 1u);
            return win_apartment_park_for_call(process, call, info);
        }
    }
    return win_apartment_finish(process, call, (uint32_t)call->result, info);
}

static xxemul_status win_apartment_prepare_inputs(xxemul_windows *process, win_apartment_call *call, xxemul_step_info *info)
{
    while (call->cursor < call->interface_count) {
        win_apartment_interface *argument = &call->interfaces[call->cursor];
        if (argument->flags == WIN_RPC_GUEST_INTERFACE_IN && argument->value) {
            win_apartment_set_callback(call, WIN_APARTMENT_INPUT_RETAIN, call->caller, 1u, &argument->value, 1u);
            if (win_apartment_start_callback(process, call, info)) return XXEMUL_STATUS_OK;
            call->result = 0x80004003u;
            return win_apartment_cleanup_inputs(process, call, info);
        }
        ++call->cursor;
    }
    win_apartment_set_callback(call, WIN_APARTMENT_SOURCE_INVOKE, call->owner, call->slot, call->args, call->count);
    return win_apartment_park_for_call(process, call, info);
}

static uint32_t win_apartment_publish_outputs(xxemul_windows *process, win_apartment_call *call, uint32_t result)
{
    const uint8_t width = win_word_size(process->emulator);
    for (size_t i = 0u; i < call->interface_count; ++i) {
        const win_apartment_interface *argument = &call->interfaces[i];
        if (!(argument->flags & WIN_RPC_GUEST_INTERFACE_OUT) || !argument->output) continue;
        if (argument->flags & WIN_RPC_GUEST_VARIANT) {
            uint8_t converted[24];
            size_t size = width == 8u ? 24u : 16u;
            if (!win_read(process, argument->value, converted, size)) return 0x80004003u;
            uint16_t type = win_le16(converted);
            if (win_variant_interface_type(type)) {
                uint64_t object = width == 8u ? win_le64(converted + 8u) : win_le32(converted + 8u), proxy = 0u;
                if (object && !(result & UINT32_C(0x80000000))) {
                    uint32_t hr = win_apartment_make_proxy(process, call->owner, call->caller, object,
                                    type == 9u ? win_rpc_guest_idispatch : win_rpc_iunknown, 0u, &proxy);
                    if (hr) {
                        result = hr;
                        win_apartment_queue_release(process, call->owner, object);
                    }
                } else if (object) win_apartment_queue_release(process, call->owner, object);
                if (width == 8u) win_put64(converted + 8u, proxy);
                else win_put32(converted + 8u, (uint32_t)proxy);
            } else if (win_variant_kind(type) == WIN_VARIANT_UNSUPPORTED || (type & 0x4000u)) {
                uint64_t ignored = 0u;
                (void)win_variant_clear(process, argument->value, &ignored);
                return 0x80004001u;
            } else if (result & UINT32_C(0x80000000)) {
                uint64_t ignored = 0u;
                (void)win_variant_clear(process, argument->value, &ignored);
            }
            if (!(result & UINT32_C(0x80000000)) && !win_write(process, argument->output, converted, size)) return 0x80004003u;
        } else {
            uint64_t object, proxy = 0u;
            if (!win_load(process, argument->value, width, &object)) return 0x80004003u;
            if (object && !(result & UINT32_C(0x80000000))) {
                uint32_t hr = win_apartment_make_proxy(process, call->owner, call->caller, object, argument->iid, 0u, &proxy);
                if (hr) {
                    result = hr;
                    win_apartment_queue_release(process, call->owner, object);
                }
            } else if (object) win_apartment_queue_release(process, call->owner, object);
            if (!(result & UINT32_C(0x80000000)) && !win_store(process, argument->output, width, proxy)) return 0x80004003u;
        }
    }
    return result;
}

static xxemul_status win_apartment_drop_acquired(xxemul_windows *process, win_apartment_call *call,
                                                  uint64_t object, uint32_t result, xxemul_step_info *info)
{
    call->result = result;
    if (object) {
        uint32_t current = process->threads[process->thread_current].id;
        win_apartment_set_callback(call, WIN_APARTMENT_INPUT_DROP, current, 2u, &object, 1u);
        if (win_apartment_start_callback(process, call, info)) return XXEMUL_STATUS_OK;
    }
    return win_apartment_cleanup_inputs(process, call, info);
}

static xxemul_status win_apartment_continue(xxemul_windows *process, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    if (!process->apartment || !thread->apartment_frame || thread->apartment_frame > WIN_APARTMENT_CALLS)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_apartment_call *call = &process->apartment->calls[thread->apartment_frame - 1u];
    const uint8_t width = win_word_size(process->emulator);
    uint64_t expected = call->call_sp + (width == 8u ? 8u : 4u * (call->callback_count + 1u));
    if (!call->kind || call->callback_owner != thread->id || process->emulator->x86.gpr[XXEMUL_X86_RSP] != expected)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    uint32_t result = (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX];
    win_apartment_restore_pump(process, call);
    switch (call->phase) {
        case WIN_APARTMENT_SOURCE_QUERY:
        case WIN_APARTMENT_PROXY_QUERY: {
            uint64_t object = 0u;
            if (result & UINT32_C(0x80000000)) return win_apartment_finish(process, call, result, info);
            if (!win_load(process, call->scratch + 16u, width, &object))
                return win_apartment_finish(process, call, 0x80004003u, info);
            if (!object) return win_apartment_finish(process, call, 0x80004002u, info);
            if (call->phase == WIN_APARTMENT_SOURCE_QUERY) {
                result = win_apartment_make_stream(process, call, object);
            } else {
                uint64_t proxy = 0u;
                result = win_apartment_make_proxy(process, call->owner, call->caller, object, call->iid, call->identity, &proxy);
                if (!result && !win_store(process, call->output, width, proxy)) result = 0x80004003u;
            }
            if (result) return win_apartment_drop_acquired(process, call, object, result, info);
            return win_apartment_finish(process, call, result, info);
        }
        case WIN_APARTMENT_INPUT_RETAIN: {
            win_apartment_interface *argument = &call->interfaces[call->cursor];
            result = win_apartment_make_proxy(process, call->caller, call->owner, argument->value, argument->iid, 0u, &argument->proxy);
            if (result) return win_apartment_drop_acquired(process, call, argument->value, result, info);
            call->args[argument->index] = argument->proxy;
            ++call->cursor;
            return win_apartment_prepare_inputs(process, call, info);
        }
        case WIN_APARTMENT_SOURCE_INVOKE:
            call->result = win_apartment_publish_outputs(process, call, result);
            return win_apartment_cleanup_inputs(process, call, info);
        case WIN_APARTMENT_INPUT_DROP:
            return win_apartment_cleanup_inputs(process, call, info);
        case WIN_APARTMENT_DROP:
            return win_apartment_finish(process, call, 0u, info);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static int win_apartment_dispatch(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    win_apartment_state *state = process->apartment;
    if (!state || state->closing) return 0;
    for (size_t i = 0u; i < WIN_APARTMENT_CALLS; ++i) {
        win_apartment_call *call = &state->calls[i];
        if (!call->kind || !call->queued) continue;
        const unsigned slot = win_window_thread_slot(process, call->callback_owner);
        if (slot == WIN_MAX_THREADS) {
            call->queued = 0u;
            call->result = WIN_RPC_E_DISCONNECTED;
            *status = win_apartment_cleanup_inputs(process, call, info);
            return 1;
        }
        win_thread_context *thread = &process->threads[slot];
        if (thread->suspended) continue;
        const uint64_t ip = thread->cpu.ip;
        if (thread->blocked != WIN_APARTMENT_WAIT_STATE && ip != process->runtime_base + WIN_WINDOW_WAIT_OFFSET &&
            ip != process->runtime_base + WIN_DIALOG_WAIT_OFFSET) continue;
        process->thread_current = slot;
        win_thread_restore(process, thread);
        if (win_apartment_start_callback(process, call, info)) {
            *status = XXEMUL_STATUS_OK;
        } else {
            call->queued = 0u;
            call->result = 0x80004003u;
            *status = win_apartment_cleanup_inputs(process, call, info);
        }
        return 1;
    }
    return 0;
}

static uint32_t win_apartment_decode_arguments(xxemul_windows *process, win_apartment_call *call,
                                               const win_rpc_guest_method *method, uint8_t width)
{
    for (unsigned i = 0u; i < method->interface_count; ++i) {
        const win_rpc_guest_interface *item = &method->interfaces[i];
        win_apartment_interface *argument = &call->interfaces[i];
        unsigned index = width == 8u ? item->x64_index : item->x86_word;
        if (!index || index >= call->count) return 0x80004001u;
        argument->index = (uint8_t)index;
        argument->flags = (uint8_t)(item->flags & ~WIN_RPC_GUEST_OPTIONAL);
        if (item->iid_argument == WIN_RPC_GUEST_STATIC_IID) {
            memcpy(argument->iid, item->iid, sizeof(argument->iid));
        } else if (item->iid_argument >= call->count || !call->args[item->iid_argument] ||
                   !win_read(process, call->args[item->iid_argument], argument->iid, sizeof(argument->iid))) {
            return 0x80004003u;
        }
        if (argument->flags == WIN_RPC_GUEST_INTERFACE_IN) {
            argument->value = call->args[index];
        } else if (argument->flags == WIN_RPC_GUEST_INTERFACE_OUT ||
                   argument->flags == (WIN_RPC_GUEST_INTERFACE_OUT | WIN_RPC_GUEST_VARIANT)) {
            argument->output = call->args[index];
            if (!argument->output && (item->flags & WIN_RPC_GUEST_OPTIONAL)) continue;
            if (!argument->output) return 0x80004003u;
            argument->value = call->scratch + 32u + i * 24u;
            const uint8_t zero[24] = {0};
            size_t size = (argument->flags & WIN_RPC_GUEST_VARIANT) ? (width == 8u ? 24u : 16u) : width;
            if (!win_write(process, argument->value, zero, size) || !win_write(process, argument->output, zero, size))
                return 0x80004003u;
            call->args[index] = argument->value;
        } else return 0x80004001u;
    }
    call->interface_count = method->interface_count;
    return 0u;
}

static int win_apartment_proxy_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    const uint64_t first = process->runtime_base + WIN_APARTMENT_PROXY_THUNK_OFFSET;
    if (ip == process->runtime_base + WIN_APARTMENT_RETURN_OFFSET) {
        *status = win_apartment_continue(process, info);
        return 1;
    }
    if (ip < first || ip - first >= WIN_RPC_GUEST_METHODS * WIN_THUNK_STRIDE || (ip - first) % WIN_THUNK_STRIDE) return 0;
    const unsigned method_slot = (unsigned)((ip - first) / WIN_THUNK_STRIDE);
    const uint8_t width = win_word_size(process->emulator);
    uint64_t address, return_ip;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_get_arg(process, 0u, &address) ||
        !win_load(process, process->emulator->x86.gpr[XXEMUL_X86_RSP], width, &return_ip)) return 1;
    win_apartment_proxy *proxy = win_apartment_find_proxy(process, address);
    if (!proxy) return 1;
    const win_thread_context *caller = &process->threads[process->thread_current];
    const uint8_t count = method_slot < 3u ? (method_slot ? 1u : 3u) : method_slot < proxy->profile->method_count ?
                          (width == 8u ? proxy->profile->methods[method_slot].x64_args : proxy->profile->methods[method_slot].x86_words) : 0u;
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!count || count > WIN_RPC_GUEST_ARGUMENTS) return 1;
    uint64_t args[WIN_RPC_GUEST_ARGUMENTS];
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    for (uint8_t i = 0u; i < count; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    uint32_t result = 0u;
    uint8_t iid[16];
    if (caller->id != proxy->client) result = 0x8001010eu; /* RPC_E_WRONG_THREAD */
    else if (method_slot == 0u) {
        if (!args[1] || !args[2] || !win_store(process, args[2], width, 0u) || !win_read(process, args[1], iid, sizeof(iid))) return 1;
        if (!memcmp(iid, win_rpc_iunknown, sizeof(iid)) || !memcmp(iid, proxy->iid, sizeof(iid))) {
            win_apartment_proxy *identity = !memcmp(iid, win_rpc_iunknown, sizeof(iid)) && proxy->identity ?
                                            win_apartment_find_proxy(process, proxy->identity) : proxy;
            if (!identity || identity->references == UINT32_MAX) result = 0x8007000eu;
            else {
                if (!win_store(process, args[2], width, identity->address)) return 1;
                ++identity->references;
            }
        } else if (!proxy->object) result = WIN_RPC_E_DISCONNECTED;
        else {
            win_rpc_guest_abi profile;
            if (!win_rpc_guest_profile(process, iid, &profile)) result = 0x80004002u;
            else if (proxy->references == UINT32_MAX) result = 0x8007000eu;
            else {
                win_apartment_call *call = win_apartment_allocate_call(process, WIN_APARTMENT_QUERY, 1);
                if (!call) result = 0x8007000eu;
                else {
                    call->output = args[2];
                    call->identity = proxy->identity ? proxy->identity : proxy->address;
                    call->caller = caller->id;
                    call->owner = proxy->owner;
                    call->return_ip = return_ip;
                    call->caller_count = count;
                    memcpy(call->iid, iid, sizeof(iid));
                    if (!win_write(process, call->scratch, iid, sizeof(iid)) || !win_store(process, call->scratch + 16u, width, 0u)) {
                        win_apartment_clear_call(process, call);
                        return 1;
                    }
                    uint64_t query[] = {proxy->object, call->scratch, call->scratch + 16u};
                    ++proxy->references;
                    call->held_proxy = proxy->address;
                    win_apartment_set_callback(call, WIN_APARTMENT_PROXY_QUERY, proxy->owner, 0u, query, 3u);
                    *status = win_apartment_park_for_call(process, call, info);
                    return 1;
                }
            }
        }
    } else if (method_slot == 1u) {
        if (proxy->references < UINT32_MAX) ++proxy->references;
        result = proxy->references;
    } else if (method_slot == 2u) {
        if (proxy->references > 1u) result = --proxy->references;
        else if (!proxy->object) win_apartment_remove_proxy(process, proxy);
        else {
            win_apartment_call *call = win_apartment_allocate_call(process, WIN_APARTMENT_RELEASE, 0);
            if (!call) result = proxy->references;
            else {
                call->caller = caller->id;
                call->return_ip = return_ip;
                call->caller_count = count;
                win_apartment_set_callback(call, WIN_APARTMENT_DROP, proxy->owner, 2u, &proxy->object, 1u);
                win_apartment_remove_proxy(process, proxy);
                *status = win_apartment_park_for_call(process, call, info);
                return 1;
            }
        }
    } else if (!proxy->object) result = WIN_RPC_E_DISCONNECTED;
    else if (proxy->references == UINT32_MAX) result = 0x8007000eu;
    else {
        const win_rpc_guest_method *method = &proxy->profile->methods[method_slot];
        win_apartment_call *call = win_apartment_allocate_call(process, WIN_APARTMENT_INVOKE, method->interface_count != 0u);
        if (!call) result = 0x8007000eu;
        else {
            call->caller = caller->id;
            call->owner = proxy->owner;
            call->return_ip = return_ip;
            call->caller_count = count;
            call->count = count;
            call->slot = (uint8_t)method_slot;
            memcpy(call->args, args, count * sizeof(*args));
            memcpy(call->xmm, process->emulator->x86.xmm, sizeof(call->xmm));
            call->args[0] = proxy->object;
            result = win_apartment_decode_arguments(process, call, method, width);
            if (!result && (method->flags & WIN_RPC_GUEST_DISPATCH_INVOKE)) {
                result = win_rpc_guest_copy_dispatch_arguments(process, call->args[5], &call->dispatch_copy);
                if (!result) call->args[5] = call->dispatch_copy;
            }
            if (!result) {
                ++proxy->references;
                call->held_proxy = proxy->address;
                *status = win_apartment_prepare_inputs(process, call, info);
                return 1;
            }
            win_apartment_clear_call(process, call);
        }
    }
    win_apartment_return_value(process, return_ip, count, result, info);
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static int win_apartment_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                             xxemul_step_info *info, xxemul_status *status)
{
    if (!win_equal(api->module, "ole32.dll")) return 0;
    if (win_equal(api->name, "CoGetInterfaceAndReleaseStream")) {
        uint32_t result = win_apartment_unmarshal(process, args);
        win_apartment_return_value(process, return_ip, 3u, result, info);
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
    if (!win_equal(api->name, "CoMarshalInterThreadInterfaceInStream")) return 0;
    const uint8_t width = win_word_size(process->emulator);
    win_thread_context *thread = &process->threads[process->thread_current];
    uint8_t iid[16];
    uint32_t result;
    if (!args[0] || !args[2] || !win_store(process, args[2], width, 0u) || !win_read(process, args[0], iid, sizeof(iid)))
        result = 0x80070057u;
    else if (!thread->com_references) result = 0x800401f0u;
    else {
        win_rpc_guest_abi profile;
        if (!win_rpc_guest_profile(process, iid, &profile)) result = 0x80004002u;
        else {
            win_apartment_call *call = win_apartment_allocate_call(process, WIN_APARTMENT_MARSHAL, args[1] != 0u);
            if (!call) result = 0x8007000eu;
            else {
                call->caller = thread->id;
                call->output = args[2];
                call->return_ip = return_ip;
                call->caller_count = 3u;
                memcpy(call->iid, iid, sizeof(iid));
                if (!args[1]) result = win_apartment_make_stream(process, call, 0u);
                else {
                    result = 0x80004003u;
                    if (win_write(process, call->scratch, iid, sizeof(iid)) && win_store(process, call->scratch + 16u, width, 0u)) {
                        uint64_t query[] = {args[1], call->scratch, call->scratch + 16u};
                        win_apartment_set_callback(call, WIN_APARTMENT_SOURCE_QUERY, thread->id, 0u, query, 3u);
                        if (win_apartment_start_callback(process, call, info)) {
                            *status = XXEMUL_STATUS_OK;
                            return 1;
                        }
                    }
                }
                win_apartment_clear_call(process, call);
            }
        }
    }
    win_apartment_return_value(process, return_ip, 3u, result, info);
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static void win_apartment_abandon_thread(xxemul_windows *process, uint32_t owner)
{
    win_apartment_state *state = process->apartment;
    if (!state || state->closing) return;
    for (size_t i = 0u; i < state->proxy_count; ++i) {
        win_apartment_proxy *proxy = &state->proxies[i];
        if (!proxy->address) continue;
        if (proxy->owner == owner) proxy->object = 0u;
        if (proxy->client == owner) {
            win_apartment_queue_release(process, proxy->owner, proxy->object);
            win_apartment_remove_proxy(process, proxy);
        }
    }
    for (size_t i = 0u; i < WIN_APARTMENT_CALLS; ++i) {
        win_apartment_call *call = &state->calls[i];
        if (!call->kind) continue;
        if (call->caller == owner) {
            call->caller = 0u;
            if (call->queued) call->callback_owner = 0u;
        }
        if (call->callback_owner == owner) {
            call->callback_owner = 0u;
            call->queued = 1u;
        }
    }
}

static void win_apartment_destroy(xxemul_windows *process)
{
    win_apartment_state *state = process->apartment;
    if (!state) return;
    for (size_t i = 0u; i < state->proxy_count; ++i) free(state->proxies[i].profile);
    free(state->proxies);
    free(state->packets);
    free(state);
    process->apartment = NULL;
}

#else

static void win_apartment_abandon_thread(xxemul_windows *process, uint32_t owner)
{
    (void)process;
    (void)owner;
}

static void win_apartment_destroy(xxemul_windows *process)
{
    (void)process;
}

#endif
