#define WIN_STACK_PAGE UINT64_C(0x1000)
#define WIN_STACK_OVERFLOW UINT32_C(0xc00000fd)

static uint64_t win_stack_guard_size(const xxemul_windows *p)
{
    return win_word_size(p->emulator) == 8u ? 3u * WIN_STACK_PAGE : 2u * WIN_STACK_PAGE;
}

static uint64_t win_stack_guarantee_address(const xxemul_windows *p, const win_thread_context *thread)
{
    return thread->teb_base + (win_word_size(p->emulator) == 8u ? 0x1748u : 0xf78u);
}

static int win_stack_sizes(const xxemul_windows *p, uint64_t *reserve, uint64_t *commit, int explicit_commit)
{
    (void)p;
    (void)explicit_commit;
    if (*reserve > WIN_SPARSE_MAX_RESERVED || *commit > WIN_SPARSE_MAX_RESERVED) return 0;
    /* Windows compares the sizes as given: a commit that leaves no reserve grows the reserve in MiB units. */
    if (*commit >= *reserve) *reserve = (*commit + WIN_MAIN_STACK_RESERVE - 1u) & ~(WIN_MAIN_STACK_RESERVE - 1u);
    if (!*reserve) *reserve = WIN_MAIN_STACK_RESERVE;
    *reserve = (*reserve + WIN_ALLOCATION_GRANULARITY - 1u) & ~(WIN_ALLOCATION_GRANULARITY - 1u);
    *commit = (*commit + WIN_STACK_PAGE - 1u) & ~(WIN_STACK_PAGE - 1u);
    if (*commit < WIN_STACK_PAGE) *commit = WIN_STACK_PAGE;
    return *reserve <= WIN_SPARSE_MAX_RESERVED;
}

/* The hot page view sees ordinary committed and reserved pages. Only the
 * slow path for a guard access has to know which pages make up a stack. */
static int win_stack_pages(xxemul_windows *p, win_sparse *s, uint64_t allocation,
                           uint64_t first, uint64_t end, uint16_t protect, int clear)
{
    if (s) {
        size_t index = (size_t)((first - s->base) / WIN_STACK_PAGE);
        size_t last = (size_t)((end - s->base) / WIN_STACK_PAGE);
        if (!win_sparse_ensure(s, index)) return 0;
        for (; index < last; ++index) *win_sparse_page(s, index) = protect;
    } else {
        size_t index = (size_t)((first - p->emulator->region_address) / WIN_STACK_PAGE);
        size_t last = (size_t)((end - p->emulator->region_address) / WIN_STACK_PAGE);
        for (; index < last; ++index) {
            win_memory_page *m = &p->memory_pages[index];
            if (protect && clear && m->state != 0x1000u)
                memset(p->emulator->region_data + index * (size_t)WIN_STACK_PAGE, 0, (size_t)WIN_STACK_PAGE);
            m->allocation = allocation;
            m->protect = protect;
            m->initial_protect = 4u;
            m->state = protect ? 0x1000u : 0x2000u;
            m->type = 0x20000u;
        }
    }
    return 1;
}

static int win_stack_initial_pages(xxemul_windows *p, win_thread_context *thread, win_sparse *s, int clear)
{
    uint64_t guard_size = win_stack_guard_size(p);
    if (guard_size > thread->stack_limit - thread->stack_allocation) guard_size = thread->stack_limit - thread->stack_allocation;
    uint64_t guard = thread->stack_limit - guard_size;
    return win_stack_pages(p, s, thread->stack_allocation, guard, thread->stack_limit, 0x104u, clear) &&
           win_stack_pages(p, s, thread->stack_allocation, thread->stack_limit, thread->stack_base, 4u, clear);
}

static int win_stack_set_limit(xxemul_windows *p, win_thread_context *thread, uint64_t limit)
{
    uint8_t width = win_word_size(p->emulator);
    if (!win_store(p, thread->teb_base + 2u * width, width, limit)) return 0;
    thread->stack_limit = limit;
    return 1;
}

static void win_stack_note_protection(xxemul_windows *p, uint64_t allocation, uint64_t end, uint32_t protect)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    if ((protect & 0x100u) && allocation && allocation == thread->stack_allocation && win_word_size(p->emulator) == 8u)
        (void)win_stack_set_limit(p, thread, end);
}

static int win_stack_is_guard(const xxemul_windows *p, win_sparse *s, uint64_t page)
{
    if (s) return (win_sparse_protection(s, (size_t)((page - s->base) / WIN_STACK_PAGE)) & 0x100u) != 0u;
    return (p->memory_pages[(size_t)((page - p->emulator->region_address) / WIN_STACK_PAGE)].protect & 0x100u) != 0u;
}

/* The guest can release its stack. Its pages are no stack from then on. */
static void win_stack_forget(xxemul_windows *p, uint64_t base)
{
    unsigned index;
    for (index = 0u; index < WIN_MAX_THREADS; ++index)
        if (p->threads[index].stack_allocation == base) p->threads[index].stack_allocation = p->threads[index].stack_top = 0u;
}

/* Returns -1 for an ordinary guard, 0 for stack overflow and 1 when the
 * faulting access can proceed on newly committed stack pages. */
static int win_stack_guard(xxemul_windows *p, win_sparse *s, uint64_t allocation, uint64_t page)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    uint64_t guarantee = 0, guard = win_stack_guard_size(p), end = page + WIN_STACK_PAGE;
    uint64_t emergency = allocation + WIN_STACK_PAGE;
    if (!allocation || allocation != thread->stack_allocation || page >= thread->stack_top) return -1;
    while (end < thread->stack_top && win_stack_is_guard(p, s, end)) end += WIN_STACK_PAGE;
    (void)win_load(p, win_stack_guarantee_address(p, thread), 4u, &guarantee);
    /* The guest dispatcher also needs room for its saved register context. */
    if (guarantee < 0x3000u) guarantee = 0x3000u;
    if (page >= emergency + guarantee + guard &&
        win_stack_pages(p, s, allocation, page - guard, page, 0x104u, 1) &&
        win_stack_pages(p, s, allocation, page, end, 4u, 1) &&
        win_stack_set_limit(p, thread, page)) return 1;
    /* Make the remaining stack available to the guest exception handler.
     * The bottom page stays reserved even when the guard is exhausted. */
    (void)win_stack_pages(p, s, allocation, emergency, end, 4u, 1);
    (void)win_stack_set_limit(p, thread, emergency);
    p->emulator->windows_exception_code = WIN_STACK_OVERFLOW;
    return 0;
}

static uint64_t win_stack_reset(xxemul_windows *p, uint64_t sp)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    uint64_t bottom = thread->stack_allocation, guarantee = 0u, guard;
    uint64_t limit = sp & ~(WIN_STACK_PAGE - 1u);
    if (!bottom || sp <= bottom || sp >= thread->stack_top) return 0u;
    (void)win_load(p, win_stack_guarantee_address(p, thread), 4u, &guarantee);
    guard = guarantee ? guarantee + WIN_STACK_PAGE : 2u * WIN_STACK_PAGE;
    if (limit < bottom + WIN_STACK_PAGE + guard) return 0u;
    return win_stack_pages(p, win_sparse_find(p, bottom), bottom, limit - guard, limit, 0x104u, 1) &&
           (win_word_size(p->emulator) == 4u || win_stack_set_limit(p, thread, limit));
}

/* The exception dispatcher writes a whole record below SP. Probe downward
 * first so a write at the bottom cannot skip a stack guard. */
static int win_stack_probe_dispatch(xxemul_windows *p, uint64_t sp, uint64_t first)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    uint64_t bottom = thread->stack_allocation;
    uint64_t page;
    if (!bottom || sp <= bottom || sp > thread->stack_top) return 1;
    if (first < bottom) {
        p->emulator->windows_exception_code = WIN_STACK_OVERFLOW;
        return 0;
    }
    for (page = (sp - 1u) & ~(WIN_STACK_PAGE - 1u);; page -= WIN_STACK_PAGE) {
        if (!xxemul_windows_memory_access(p, page, 1u, 1u, 1)) return 0;
        if (page <= first) break;
    }
    return 1;
}

/* Stacks above 1 MiB stay flat only while the heap keeps enough room. */
#define WIN_STACK_HEAP_ROOM UINT64_C(0x1800000)
static int win_stack_fits_flat(const xxemul_windows *p, uint64_t reserve, uint64_t limit)
{
    uint64_t room = limit > p->heap_cursor ? limit - p->heap_cursor : 0u;
    return reserve <= XXEMUL_WINDOWS_FLAT_STACK_MAX && room >= WIN_STACK_HEAP_ROOM && reserve <= room - WIN_STACK_HEAP_ROOM;
}

static int win_stack_main(xxemul_windows *p)
{
    win_thread_context *thread = &p->threads[0];
    uint64_t reserve = p->image_stack_reserve, commit = p->image_stack_commit;
    uint64_t startup = win_word_size(p->emulator) == 8u ? 0x4000u : 0x3000u;
    if (reserve < 0x40000u) reserve = 0x40000u;
    if (!win_stack_sizes(p, &reserve, &commit, 0)) return 0;
    if (commit < startup) commit = startup;
    if ((reserve <= WIN_MAIN_STACK_RESERVE && reserve + 0x10000u < p->runtime_base - p->heap_cursor) || win_stack_fits_flat(p, reserve, p->runtime_base)) {
        thread->stack_allocation = p->runtime_base - reserve;
        p->heap_limit = thread->stack_allocation;
    } else {
        thread->stack_allocation = win_sparse_reserve_ex(p, 0u, reserve, 4u, 0, 1);
        p->heap_limit = p->runtime_base;
    }
    if (!thread->stack_allocation) return 0;
    thread->stack_base = thread->stack_top = thread->stack_allocation + reserve;
    thread->stack_limit = thread->stack_base - commit;
    return p->heap_limit != p->runtime_base || win_stack_initial_pages(p, thread, win_sparse_find(p, thread->stack_allocation), 0);
}

static int win_stack_mark_main(xxemul_windows *p)
{
    win_thread_context *thread = &p->threads[0];
    uint64_t uncommitted = thread->stack_limit - thread->stack_allocation;
    uint64_t guard = win_stack_guard_size(p);
    if (p->heap_limit == p->runtime_base) return 1;
    return (uncommitted <= guard || win_stack_pages(p, NULL, thread->stack_allocation, thread->stack_allocation,
                                                   thread->stack_limit - guard, 0u, 0)) &&
           win_stack_initial_pages(p, thread, NULL, 0);
}

static void win_stack_release(xxemul_windows *p, uint64_t base)
{
    const uint64_t arguments[] = {base, 0u, 0x8000u};
    uint64_t ignored = 0;
    xxemul_status status;
    uint32_t last_error = p->last_error;
    if (base) (void)win_memory_api(p, "VirtualFree", arguments, &ignored, &status);
    p->last_error = last_error;
}

static int win_stack_worker(xxemul_windows *p, win_thread_context *thread, uint64_t size, uint64_t commit_override, int reservation, int crt)
{
    uint64_t reserve = reservation && size ? size : p->image_stack_reserve;
    uint64_t commit = commit_override ? commit_override : !reservation && size ? size : p->image_stack_commit;
    uint64_t minimum = (win_word_size(p->emulator) == 8u ? 0x2000u : 0x1000u) + (crt ? 0x1000u : 0u);
    uint64_t base = 0;
    xxemul_status status;
    if (!win_stack_sizes(p, &reserve, &commit, size && !reservation)) return 0;
    if (commit < minimum) commit = minimum;
    if (reserve <= WIN_MAIN_STACK_RESERVE || win_stack_fits_flat(p, reserve, p->heap_limit)) {
        const uint64_t arguments[] = {0u, reserve, 0x2000u, 4u};
        (void)win_memory_api(p, "VirtualAlloc", arguments, &base, &status);
    } else {
        base = win_sparse_reserve_ex(p, 0u, reserve, 4u, 0, 1);
    }
    if (!base) return 0;
    thread->stack_allocation = base;
    thread->stack_base = thread->stack_top = base + reserve;
    thread->stack_limit = thread->stack_base - commit;
    return win_stack_initial_pages(p, thread, win_sparse_find(p, base), 1);
}

static int win_stack_api(xxemul_windows *p, const char *name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    uint8_t width = win_word_size(p->emulator);
    if (win_equal(name, "GetCurrentThreadStackLimits")) {
        *status = win_store(p, arg[0], width, thread->stack_allocation) &&
                  win_store(p, arg[1], width, thread->stack_base) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    if (win_equal(name, "SetThreadStackGuarantee")) {
        uint64_t requested, previous, address = win_stack_guarantee_address(p, thread);
        uint64_t minimum = width == 8u ? 2u * WIN_STACK_PAGE : WIN_STACK_PAGE;
        *status = XXEMUL_STATUS_OK;
        if (!win_load(p, arg[0], 4u, &requested) || !win_load(p, address, 4u, &previous) ||
            !win_store(p, arg[0], 4u, previous)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        requested = (requested + WIN_STACK_PAGE - 1u) & ~(WIN_STACK_PAGE - 1u);
        if (requested && requested < minimum) requested = minimum;
        if (!thread->stack_allocation || requested >= thread->stack_top - thread->stack_allocation || requested > UINT32_MAX) {
            p->last_error = 87u;
        } else if (requested > previous && !win_store(p, address, 4u, requested)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            *result = 1u;
        }
        return 1;
    }
    return 0;
}
