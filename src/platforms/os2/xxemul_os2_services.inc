/* SPDX-License-Identifier: MIT */
/* The virtual timer advances one PIT tick per instruction, plus the time
 * spent in DosSleep, semaphore waits and synchronous speaker requests. */
static uint64_t os2_timer_clocks(uint64_t ms)
{
    return ms / 1000u * XXEMUL_DOS_AUDIO_PIT_HZ + (ms % 1000u) * XXEMUL_DOS_AUDIO_PIT_HZ / 1000u;
}

static unsigned os2_beep(xxemul_os2 *p, uint32_t frequency, uint32_t duration)
{
    if (frequency < 37u || frequency > 32767u) return 395u; /* ERROR_INVALID_FREQUENCY */
    if (p->emulator->audio && duration) {
        xxemul *machine = p->emulator;
        xxemul_pc_speaker saved = machine->pc_speaker;
        uint32_t divisor = (XXEMUL_DOS_AUDIO_PIT_HZ + frequency / 2u) / frequency;
        uint64_t clocks = os2_timer_clocks(duration);
        xxemul_dos_speaker_out(machine, 0x43u, 0xb6u);
        xxemul_dos_speaker_out(machine, 0x42u, (uint8_t)divisor);
        xxemul_dos_speaker_out(machine, 0x42u, (uint8_t)(divisor >> 8u));
        xxemul_dos_speaker_out(machine, 0x61u, 3u);
        while (clocks) {
            uint32_t step = clocks > UINT32_MAX ? UINT32_MAX : (uint32_t)clocks;
            xxemul_dos_audio_advance(machine, step);
            clocks -= step;
        }
        machine->pc_speaker = saved;
    }
    p->elapsed_ms += duration;
    return OS2_OK;
}

/* Return the image's application flags without loading any program. */
static unsigned os2_app_type(xxemul_os2 *p, uint32_t program, uint32_t output)
{
    char host[4096];
    uint8_t header[64], *value = os2_memory(p, output, 4u);
    uint32_t type = 0u;
    if (!value) return OS2_INVALID_ADDRESS;
    unsigned rc = os2_file_path(p, program, host, sizeof(host), 0);
    if (rc) return rc;
    xx_io_device *io = xx_io_file_open(host, "rb");
    if (!io) return OS2_ACCESS_DENIED;
    if (!xx_io_read_at(io, 0, header, sizeof(header))) rc = 193u;
    if (!rc && header[0] == 'M' && header[1] == 'Z') {
        uint32_t offset = os2_get32(header + 0x3cu);
        type = 0x20u; /* FAPPTYP_DOS */
        uint8_t extended[sizeof(header)];
        if (offset >= sizeof(header) && xx_io_read_at(io, offset, extended, sizeof(extended))) memcpy(header, extended, sizeof(header));
    }
    if (!rc && header[0] == 'L' && header[1] == 'X') {
        uint32_t flags = os2_get32(header + 0x10u);
        if (header[2] || header[3] || header[10] != 1u || header[11]) rc = 193u;
        type = 0x4000u | ((flags >> 8u) & 3u); /* FAPPTYP_32BIT and PM compatibility */
        switch (flags & 0x38000u) {
            case 0x08000u: type |= 0x10u; break; /* DLL */
            case 0x18000u: type |= 0x100u; break; /* protected DLL */
            case 0x20000u: type |= 0x40u; break; /* physical device driver */
            case 0x28000u: type |= 0x80u; break; /* virtual device driver */
        }
    } else if (!rc && header[0] == 'N' && header[1] == 'E') {
        type = header[0x36] == 2u ? 0x400u : header[0x0d] & 3u;
        if (header[0x0d] & 0x80u) type |= 0x10u;
    } else if (!type) rc = 193u;
    xx_io_close(io);
    if (!rc) os2_put32(value, type);
    return rc;
}

/* Open Watcom bsexcpt.h: a 176-byte CONTEXTRECORD. Advertise the control,
 * integer and selector fields. The optional x87 save area stays absent. */
static const unsigned os2_context_regs[] = {
    XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RAX, XXEMUL_X86_RBX, XXEMUL_X86_RCX, XXEMUL_X86_RDX
};

static void os2_exception_context(uint8_t *context, xxemul_x86_state *state, int restore)
{
    if (!restore) {
        memset(context, 0, 176u);
        os2_put32(context, 7u);
        os2_put32(context + 112u, state->segment[XXEMUL_X86_GS]);
        os2_put32(context + 116u, state->segment[XXEMUL_X86_FS]);
        os2_put32(context + 120u, state->segment[XXEMUL_X86_ES]);
        os2_put32(context + 124u, state->segment[XXEMUL_X86_DS]);
        os2_put32(context + 152u, (uint32_t)state->gpr[XXEMUL_X86_RBP]);
        os2_put32(context + 156u, (uint32_t)state->ip);
        os2_put32(context + 160u, state->segment[XXEMUL_X86_CS]);
        os2_put32(context + 164u, (uint32_t)state->flags);
        os2_put32(context + 168u, (uint32_t)state->gpr[XXEMUL_X86_RSP]);
        os2_put32(context + 172u, state->segment[XXEMUL_X86_SS]);
    } else if (context[0] & 1u) {
        state->gpr[XXEMUL_X86_RBP] = os2_get32(context + 152u);
        state->ip = os2_get32(context + 156u);
        state->flags = os2_get32(context + 164u) | 2u;
        state->gpr[XXEMUL_X86_RSP] = os2_get32(context + 168u);
    }
    if (context[0] & 2u) {
        for (unsigned i = 0; i < 6u; ++i) {
            unsigned reg = os2_context_regs[i];
            if (restore) state->gpr[reg] = os2_get32(context + 128u + 4u * i);
            else os2_put32(context + 128u + 4u * i, (uint32_t)state->gpr[reg]);
        }
    }
}

/* Handlers execute as ordinary guest callbacks. The arena sentinel handles
 * their returns so nested raises still obey the outer instruction limit. */
static xxemul_status os2_next_exception_handler(xxemul_os2 *p, int returned)
{
    os2_exception *call = &p->exceptions[p->exception_depth - 1u];
    xxemul_x86_state *cpu = &p->emulator->x86;
    const uint8_t *report = os2_memory(p, call->report, 20u);
    uint32_t disposition = returned ? (uint32_t)cpu->gpr[XXEMUL_X86_RAX] : 0u;
    *cpu = call->saved;
    if (disposition == UINT32_MAX && !(report[4] & 1u)) { /* XCPT_CONTINUE_EXECUTION */
        os2_exception_context(os2_memory(p, call->context, 176u), cpu, 1);
        --p->exception_depth;
        return XXEMUL_STATUS_OK;
    }
    if (!disposition && call->next != UINT32_MAX && ++call->visited <= 64u) {
        const uint8_t *entry = os2_memory(p, call->next, 8u);
        uint8_t *frame = os2_memory(p, call->context - 20u, 20u);
        if (entry && os2_memory(p, os2_get32(entry + 4u), 1u)) {
            cpu->ip = os2_get32(entry + 4u);
            cpu->gpr[XXEMUL_X86_RSP] = call->context - 20u;
            os2_put32(frame, p->arena + 16u);
            os2_put32(frame + 4u, call->report);
            os2_put32(frame + 8u, call->next);
            os2_put32(frame + 12u, call->context);
            os2_put32(frame + 16u, 0u);
            call->next = os2_get32(entry);
            return XXEMUL_STATUS_OK;
        }
    }
    --p->exception_depth;
    if (!disposition && call->next == UINT32_MAX && (report[3] & 0xc0u) != 0xc0u) return XXEMUL_STATUS_OK;
    p->exit_code = (int)os2_get32(report);
    snprintf(p->error, sizeof(p->error), "Unhandled OS/2 exception 0x%08x", (unsigned)p->exit_code);
    return XXEMUL_STATUS_HALTED;
}

static xxemul_status os2_raise_exception(xxemul_os2 *p, uint32_t report, uint32_t sp, uint32_t ip)
{
    xxemul_x86_state *cpu = &p->emulator->x86;
    uint8_t *record = os2_memory(p, report, 20u);
    uint64_t base;
    cpu->ip = ip;
    cpu->gpr[XXEMUL_X86_RSP] = sp + 4u;
    if (!record || os2_get32(record + 16u) > 4u || !os2_memory(p, report, 20u + 4u * os2_get32(record + 16u))) {
        cpu->gpr[XXEMUL_X86_RAX] = record ? OS2_INVALID_PARAMETER : OS2_INVALID_ADDRESS;
        return XXEMUL_STATUS_OK;
    }
    if (p->exception_depth == 4u || sp < p->stack_begin + 196u || !os2_memory(p, sp - 196u, 196u) ||
        xxemul_x86_get_segment_base(p->emulator, XXEMUL_X86_SS, &base) != XXEMUL_STATUS_OK || base) {
        cpu->gpr[XXEMUL_X86_RAX] = OS2_NESTING_TOO_DEEP;
        return XXEMUL_STATUS_OK;
    }
    os2_exception *call = &p->exceptions[p->exception_depth++];
    cpu->gpr[XXEMUL_X86_RAX] = OS2_OK;
    *call = (os2_exception){.saved = *cpu, .report = report, .context = sp - 176u,
                            .next = os2_get32(os2_memory(p, xxemul_os2_tib(p), 4u))};
    if (!os2_get32(record + 12u)) os2_put32(record + 12u, ip);
    os2_exception_context(os2_memory(p, call->context, 176u), cpu, 0);
    return os2_next_exception_handler(p, 0);
}
