/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The public Mach-O section types describe a template, not live storage.
 * Offsets in a 64-bit tlv_descriptor are relative to the template start.
 * Preserve the linker layout, including gaps and alignment of later fields. */
enum {
    TLV_REGULAR = 0x11, TLV_ZEROFILL = 0x12, TLV_VARIABLES = 0x13,
    TLV_POINTERS = 0x14, TLV_INIT_FUNCTIONS = 0x15
};

xxemul_status xxemul_darwin_tls_section(xxemul_darwin *p, unsigned kind, uint64_t address, uint64_t size, unsigned align)
{
    uint64_t end;
    unsigned i;
    if (!p || p->started || !size || address >= p->base || size > p->base - address ||
        !guest_range(p, address, size) || align > 27u) return XXEMUL_STATUS_INVALID_IMAGE;
    end = address + size;
    if (kind == TLV_INIT_FUNCTIONS) {
        if (size % 8u) return XXEMUL_STATUS_INVALID_IMAGE;
        for (; address < end; address += 8u) {
            uint64_t function;
            if (p->tls.init_count == sizeof(p->tls.initializers) / sizeof(p->tls.initializers[0]))
                return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            if (!load(p, address, 8, &function) || !darwin_code_pointer(p, &function)) return XXEMUL_STATUS_INVALID_IMAGE;
            p->tls.initializers[p->tls.init_count++] = function;
        }
        return XXEMUL_STATUS_OK;
    }
    /* Variable pointers are already bound by dyld fixups. */
    if (kind == TLV_POINTERS) return size % 8u ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_OK;
    if (kind == TLV_VARIABLES) {
        if (size % 24u) return XXEMUL_STATUS_INVALID_IMAGE;
    } else if (kind == TLV_REGULAR || kind == TLV_ZEROFILL) {
        if (!p->tls.end || address < p->tls.start) p->tls.start = address;
        if (end > p->tls.end) p->tls.end = end;
        if (p->tls.alignment < (UINT64_C(1) << align)) p->tls.alignment = UINT64_C(1) << align;
        if (p->tls.end - p->tls.start > DARWIN_ARENA_SIZE) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    } else return XXEMUL_STATUS_INVALID_IMAGE;
    if (p->tls.count == sizeof(p->tls.sections) / sizeof(p->tls.sections[0])) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    i = p->tls.count++;
    p->tls.sections[i].address = address;
    p->tls.sections[i].size = size;
    p->tls.sections[i].kind = kind;
    return XXEMUL_STATUS_OK;
}

static void darwin_save(const xxemul *cpu, darwin_context *saved)
{
    saved->arm = cpu->arm;
    if (cpu->arch == XXEMUL_ARCH_X86) {
        saved->x86 = cpu->x86;
        saved->mxcsr = cpu->x86_mxcsr;
        memcpy(saved->fpu, (const uint8_t *)cpu + offsetof(xxemul, x87_raw), sizeof(saved->fpu));
    }
}

static void darwin_restore(xxemul *cpu, const darwin_context *saved)
{
    cpu->arm = saved->arm;
    if (cpu->arch == XXEMUL_ARCH_X86) {
        cpu->x86 = saved->x86;
        cpu->x86_mxcsr = saved->mxcsr;
        memcpy((uint8_t *)cpu + offsetof(xxemul, x87_raw), saved->fpu, sizeof(saved->fpu));
    }
}

/* Return from a guest initializer through the normal interpreter. During
 * these callbacks new accesses use the already published thread block. */
static xxemul_status darwin_tlv_next(xxemul_darwin *p)
{
    darwin_thread *t = &p->threads[p->current];
    xxemul_arm_state *state = &p->emulator->arm;
    if (t->init_left) {
        uint64_t callback = add_thunk(p, "<Darwin TLV initializer return>", CALL_TLV_RETURN);
        if (!callback) return XXEMUL_STATUS_OUT_OF_MEMORY;
        state->pc = p->tls.initializers[--t->init_left];
        state->gpr[30] = callback;
        p->redirect = 1;
    } else {
        /* The TLV thunk preserves the caller's registers except the result.
         * darwin_step will return via the restored link register. */
        darwin_restore(p->emulator, &t->tlv_resume);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status darwin_tlv(xxemul_darwin *p, uint64_t descriptor)
{
    darwin_thread *t = &p->threads[p->current];
    const uint64_t size = p->tls.end - p->tls.start;
    uint64_t offset;
    unsigned i;
    for (i = 0; i < p->tls.count; ++i) {
        uint64_t relative = descriptor - p->tls.sections[i].address;
        if (p->tls.sections[i].kind == TLV_VARIABLES && relative < p->tls.sections[i].size && relative % 24u == 0) break;
    }
    if (i == p->tls.count || !load(p, descriptor + 16u, 8, &offset) || offset >= size)
        return darwin_error(p, XXEMUL_STATUS_INVALID_IMAGE, "Invalid Darwin thread-local descriptor");
    if (!t->initialized) {
        if (!t->storage) {
            uint64_t mask = p->tls.alignment - 1u;
            uint64_t block = allocate_guest(p, size + mask);
            if (!block) return XXEMUL_STATUS_OUT_OF_MEMORY;
            t->storage = block + ((p->tls.start - block) & mask);
        }
        memset(guest_pointer(p, t->storage, size), 0, (size_t)size);
        for (i = 0; i < p->tls.count; ++i) {
            if (p->tls.sections[i].kind == TLV_REGULAR) {
                uint64_t source = p->tls.sections[i].address, length = p->tls.sections[i].size;
                uint64_t destination = t->storage + (source - p->tls.start);
                memcpy(guest_pointer(p, destination, length), guest_pointer(p, source, length), (size_t)length);
            }
        }
        t->initialized = 1;
        p->emulator->arm.gpr[0] = t->storage + offset;
        if (p->tls.init_count) {
            darwin_save(p->emulator, &t->tlv_resume);
            t->init_left = p->tls.init_count;
            return darwin_tlv_next(p);
        }
    }
    p->emulator->arm.gpr[0] = t->storage + offset;
    return XXEMUL_STATUS_OK;
}

static xxemul_status darwin_tlv_atexit(xxemul_darwin *p, uint64_t function, uint64_t argument)
{
    darwin_thread *t = &p->threads[p->current];
    if (!darwin_code_pointer(p, &function)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (t->dtor_count == sizeof(t->dtors) / sizeof(t->dtors[0])) return XXEMUL_STATUS_OUT_OF_MEMORY;
    t->dtors[t->dtor_count].function = function;
    t->dtors[t->dtor_count++].argument = argument;
    p->emulator->arm.gpr[0] = 0;
    return XXEMUL_STATUS_OK;
}

/* Do not execute guest routines on host threads. Switch only at interpreter
 * boundaries, after the outgoing service (including x86_leave) has returned. */
static xxemul_status darwin_schedule(xxemul_darwin *p, xxemul_step_info *info)
{
    xxemul *cpu = p->emulator;
    darwin_thread *old = &p->threads[p->current];
    unsigned n;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = darwin_is_x86(p) ? cpu->x86.ip : cpu->arm.pc;
    }
    for (n = 1; n <= DARWIN_THREADS; ++n) {
        unsigned index = (p->current + n) % DARWIN_THREADS;
        darwin_thread *next = &p->threads[index];
        if (next->state != DARWIN_THREAD_RUN) continue;
        if (next != old) {
            if (old->state == DARWIN_THREAD_RUN || old->state == DARWIN_THREAD_WAIT) darwin_save(cpu, &old->context);
            darwin_restore(cpu, &next->context);
            p->current = index;
            xxemul_darwin_posix_set_errno_address(p->posix, darwin_errno_address(p));
        }
        p->quantum = DARWIN_QUANTUM;
        if (info) info->next_address = darwin_is_x86(p) ? cpu->x86.ip : cpu->arm.pc;
        return XXEMUL_STATUS_OK;
    }
    return darwin_error(p, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "Darwin threads have no runnable peer");
}

static uint64_t darwin_thread_id(const xxemul_darwin *p, unsigned index)
{
    return darwin_thread_slot(p, index) + 8u;
}

static xxemul_status darwin_thread_create(xxemul_darwin *p)
{
    xxemul_arm_state *state = &p->emulator->arm;
    uint64_t output = state->gpr[0], entry = state->gpr[2], arg = state->gpr[3], callback, sp;
    darwin_thread *t;
    unsigned index;
    if (state->gpr[1]) {
        state->gpr[0] = 45; /* ENOTSUP: only default attributes */
        return XXEMUL_STATUS_OK;
    }
    if (!guest_range(p, output, 8) || !darwin_code_pointer(p, &entry)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (index = 1; index < DARWIN_THREADS; ++index)
        if (p->threads[index].state == DARWIN_THREAD_FREE) break;
    if (index == DARWIN_THREADS) goto unavailable;
    t = &p->threads[index];
    /* Each reusable slot owns its stack and lazy TLS block in the arena. */
    if (!t->stack) t->stack = allocate_guest(p, DARWIN_THREAD_STACK);
    if (!t->stack) goto unavailable;
    callback = add_thunk(p, "<Darwin pthread return>", CALL_THREAD_RETURN);
    if (!callback) goto unavailable;
    sp = t->stack + DARWIN_THREAD_STACK;
    darwin_save(p->emulator, &t->context);
    if (darwin_is_x86(p)) {
        sp -= 8u;
        if (!store(p, sp, 8, callback)) return XXEMUL_STATUS_ADDRESS_FAULT;
        t->context.x86.ip = entry;
        t->context.x86.gpr[XXEMUL_X86_RSP] = sp;
        t->context.x86.gpr[XXEMUL_X86_RDI] = arg;
    } else {
        t->context.arm.pc = entry;
        t->context.arm.sp = sp;
        t->context.arm.gpr[0] = arg;
        t->context.arm.gpr[30] = callback;
    }
    if (!store(p, output, 8, darwin_thread_id(p, index)) || !store(p, darwin_thread_slot(p, index), 4, 0))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    t->initialized = t->exit_process = 0;
    t->sort_depth = t->joiner = t->init_left = t->dtor_count = 0;
    t->state = DARWIN_THREAD_RUN;
    ++p->live;
    state->gpr[0] = 0;
    return XXEMUL_STATUS_OK;
unavailable:
    state->gpr[0] = 35; /* Darwin EAGAIN */
    return XXEMUL_STATUS_OK;
}

static xxemul_status darwin_thread_finish(xxemul_darwin *p)
{
    darwin_thread *t = &p->threads[p->current];
    xxemul_arm_state *state = &p->emulator->arm;
    if (t->dtor_count) {
        uint64_t callback = add_thunk(p, "<Darwin TLV destructor return>", CALL_TLV_DTOR_RETURN);
        if (!callback) return XXEMUL_STATUS_OUT_OF_MEMORY;
        --t->dtor_count;
        state->pc = t->dtors[t->dtor_count].function;
        state->gpr[0] = t->dtors[t->dtor_count].argument;
        state->gpr[30] = callback;
        p->redirect = 1;
        return XXEMUL_STATUS_OK;
    }
    if (t->exit_process || p->live == 1) {
        p->exit_code = t->exit_process ? (int)(uint32_t)t->result : 0;
        p->live = 1;
        return darwin_finish(p);
    }
    --p->live;
    t->state = DARWIN_THREAD_DONE;
    if (t->joiner) {
        if (t->result_address && !store(p, t->result_address, 8, t->result)) return XXEMUL_STATUS_ADDRESS_FAULT;
        p->threads[t->joiner - 1u].state = DARWIN_THREAD_RUN;
        t->state = DARWIN_THREAD_FREE;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status darwin_thread_exit(xxemul_darwin *p, uint64_t result, int exit_process)
{
    darwin_thread *t = &p->threads[p->current];
    t->result = result;
    t->exit_process = exit_process;
    return darwin_thread_finish(p);
}

static xxemul_status darwin_pthread(xxemul_darwin *p, const char *name)
{
    xxemul_arm_state *state = &p->emulator->arm;
    uint64_t id = state->gpr[0], output = state->gpr[1];
    if (!strcmp(name, "_pthread_create")) return darwin_thread_create(p);
    if (!strcmp(name, "_pthread_exit")) return darwin_thread_exit(p, id, 0);
    if (!strcmp(name, "_pthread_self")) state->gpr[0] = darwin_thread_id(p, p->current);
    else if (!strcmp(name, "_pthread_equal")) state->gpr[0] = id == output;
    else if (!strcmp(name, "_sched_yield")) {
        p->quantum = 1;
        state->gpr[0] = 0;
    } else { /* pthread_join */
        unsigned index;
        darwin_thread *target;
        for (index = 0; index < DARWIN_THREADS; ++index)
            if (p->threads[index].state != DARWIN_THREAD_FREE && darwin_thread_id(p, index) == id) break;
        if (index == DARWIN_THREADS) state->gpr[0] = 3; /* ESRCH */
        else if (index == p->current) state->gpr[0] = 11; /* EDEADLK */
        else if (p->threads[index].joiner) state->gpr[0] = 22; /* EINVAL */
        else {
            target = &p->threads[index];
            if (output && !guest_range(p, output, 8)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (target->state == DARWIN_THREAD_DONE) {
                if (output && !store(p, output, 8, target->result)) return XXEMUL_STATUS_ADDRESS_FAULT;
                target->state = DARWIN_THREAD_FREE;
            } else {
                target->joiner = p->current + 1u;
                target->result_address = output;
                p->threads[p->current].state = DARWIN_THREAD_WAIT;
            }
            state->gpr[0] = 0;
        }
    }
    return XXEMUL_STATUS_OK;
}
