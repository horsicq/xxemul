/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* macOS programs for x86-64. Included by xxemul_darwin.c.
 *
 * The runtime services are written against the ARM64 calling convention: x0-x7
 * hold the arguments, x30 the return address, sp the stack arguments. For an
 * x86-64 guest that state is a shadow: it is filled from the System V registers
 * when a service starts and copied back when it is done. A service that waits
 * for the keyboard or fails leaves the guest's own registers alone. */

static const unsigned darwin_x86_arguments[6] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_R8, XXEMUL_X86_R9};

static int darwin_is_x86(const xxemul_darwin *process)
{
    return process->emulator->arch == XXEMUL_ARCH_X86;
}

/* The guest arrived there by returning, not by a call. */
static int darwin_is_return(enum darwin_call call)
{
    return call == CALL_RETURN || call == CALL_QSORT_RETURN || call == CALL_ARCHIVE_RETURN || call == CALL_INITIALIZER_RETURN ||
           call == CALL_ATEXIT_RETURN || call == CALL_THREAD_RETURN || call == CALL_TLV_RETURN || call == CALL_TLV_DTOR_RETURN;
}

static int darwin_x86_enter(xxemul_darwin *process, const struct darwin_thunk *thunk)
{
    const xxemul_x86_state *x86 = &process->emulator->x86;
    xxemul_arm_state *state = &process->emulator->arm;
    unsigned i;
    for (i = 0; i < 6u; ++i) state->gpr[i] = x86->gpr[darwin_x86_arguments[i]];
    state->sp = x86->gpr[XXEMUL_X86_RSP];
    state->pc = x86->ip;
    state->gpr[30] = 0;
    if (darwin_is_return(thunk->call)) {
        state->gpr[0] = x86->gpr[XXEMUL_X86_RAX];
        return 1;
    }
    if (!load(process, state->sp, 8, &state->gpr[30])) return 0;
    state->sp += 8u;
    state->gpr[8] = state->gpr[0]; /* where a structure is returned */
    for (i = 6u; i < 8u; ++i)
        if (!load(process, state->sp + (i - 6u) * 8u, 8, &state->gpr[i])) state->gpr[i] = 0;
    if (strstr(thunk->name, "_chkstk_darwin") != NULL) state->gpr[0] = x86->gpr[XXEMUL_X86_RAX]; /* keeps every register */
    return 1;
}

static int darwin_x86_leave(xxemul_darwin *process)
{
    xxemul_x86_state *x86 = &process->emulator->x86;
    const xxemul_arm_state *state = &process->emulator->arm;
    uint64_t sp = state->sp;
    unsigned i;
    if (process->redirect && state->pc != state->gpr[30]) { /* it calls the guest */
        sp -= 8u;
        if (!store(process, sp, 8, state->gpr[30])) return 0;
        for (i = 0; i < 4u; ++i) x86->gpr[darwin_x86_arguments[i]] = state->gpr[i];
    }
    x86->gpr[XXEMUL_X86_RAX] = state->gpr[0];
    x86->gpr[XXEMUL_X86_RSP] = sp;
    x86->ip = state->pc;
    return 1;
}

/* Unnamed arguments: a register for each of the first six integers and eight
 * floating values, counted apart, and then the stack; a va_list says how many
 * of either are gone. */
static int darwin_x86_varargs(xxemul_darwin *process, unsigned named, uint64_t list)
{
    uint64_t gp = named * 8u, fp = 48u, overflow = process->emulator->arm.sp, save = 0;
    if (list && (!load(process, list, 4, &gp) || !load(process, list + 4u, 4, &fp) || !load(process, list + 8u, 8, &overflow) || !load(process, list + 16u, 8, &save)))
        return 0;
    process->varargs.gp = (uint32_t)gp;
    process->varargs.fp = (uint32_t)fp;
    process->varargs.save = save;
    process->varargs.in_registers = list == 0;
    process->varargs.overflow = overflow;
    return 1;
}

static int darwin_x86_next_vararg(xxemul_darwin *process, int floating, uint64_t *value)
{
    if (floating ? process->varargs.fp <= 160u : process->varargs.gp <= 40u) {
        const uint32_t at = floating ? process->varargs.fp : process->varargs.gp;
        if (floating) process->varargs.fp += 16u;
        else process->varargs.gp += 8u;
        if (!process->varargs.in_registers) return load(process, process->varargs.save + at, 8, value);
        if (floating) memcpy(value, process->emulator->x86.xmm[(at - 48u) / 16u], 8);
        else *value = process->emulator->arm.gpr[at / 8u];
        return 1;
    }
    if (!load(process, process->varargs.overflow, 8, value)) return 0;
    process->varargs.overflow += 8u;
    return 1;
}

xxemul_status xxemul_darwin_handle_syscall(xxemul_darwin *process, uint64_t next_ip)
{
    xxemul_x86_state *x86;
    xxemul_arm_state *state;
    xxemul_status status;
    unsigned i;
    if (process == NULL || !process->started || !darwin_is_x86(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    x86 = &process->emulator->x86;
    state = &process->emulator->arm;
    /* The class is in the high byte: 2 is Unix; Mach traps are not described. */
    if ((x86->gpr[XXEMUL_X86_RAX] & UINT64_C(0xff000000)) != UINT64_C(0x02000000)) {
        snprintf(process->error, sizeof(process->error), "Unsupported Darwin system call: 0x%" PRIx64, x86->gpr[XXEMUL_X86_RAX]);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    for (i = 0; i < 6u; ++i) state->gpr[i] = x86->gpr[i == 3u ? XXEMUL_X86_R10 : darwin_x86_arguments[i]];
    state->gpr[16] = x86->gpr[XXEMUL_X86_RAX];
    state->sp = x86->gpr[XXEMUL_X86_RSP];
    state->pstate = 0;
    status = xxemul_darwin_handle_svc(process, UINT64_C(0x80));
    if (status != XXEMUL_STATUS_OK) return status;
    x86->gpr[XXEMUL_X86_RCX] = next_ip;
    x86->gpr[XXEMUL_X86_R11] = x86->flags;
    x86->gpr[XXEMUL_X86_RAX] = state->gpr[0];
    x86->flags = (x86->flags & ~UINT64_C(1)) | ((state->pstate & UINT32_C(0x20000000)) != 0u);
    return XXEMUL_STATUS_OK;
}
