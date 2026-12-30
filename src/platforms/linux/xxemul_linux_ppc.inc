/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Linux PowerPC register layouts. Both use a 48-word set of general
 * registers. On 32-bit PowerPC uc_regs points into the ucontext. On
 * 64-bit PowerPC the register sets follow the sigcontext header and
 * the vector area is aligned inside vmx_reserve. */
static tux_frame tux_ppc_frame(int wide)
{
    /* Reserve the caller linkage area below ucontext and keep all the
     * registers visible to a SA_SIGINFO handler at their ABI offsets. */
    static const tux_frame ppc32 = {1664, 1264, 80, 272, 132, 464, 1392};
    static const tux_frame ppc64 = {1968, 1824, 128, 360, 168, 744, 1952};
    return wide ? ppc64 : ppc32;
}

static void tux_ppc_save(const xxemul_linux_process *process, uint8_t *data, tux_frame f,
                         uint64_t base, uint64_t resume, unsigned sig)
{
    const xxemul *e = process->emulator;
    const unsigned width = process->is_64 ? 8u : 4u;
    const unsigned vr = f.fpu + (process->is_64 ? 280u : 272u);
    const unsigned vsx = process->is_64 ? vr + 544u : f.code + 16u;
    const unsigned first = process->big_endian ? 0u : 1u;
    unsigned i;
    linux_put_value(process, data, 0, e->ppc.gpr[1], width);
    if (process->is_64) {
        linux_put_value(process, data, f.machine - 32u, sig, 4);
        linux_put_value(process, data, f.machine - 24u, process->sigaction_table[sig].handler, 8);
        linux_put_value(process, data, f.machine - 8u, base + f.machine, 8);
        linux_put_value(process, data, f.fpu + 264u, base + vr, 8);
    } else linux_put_value(process, data, f.context + 48u, base + f.machine, 4);
    for (i = 0; i < 32u; ++i) {
        linux_put_value(process, data, f.machine + i * width, e->ppc.gpr[i], width);
        linux_put_value(process, data, f.fpu + i * 8u, e->ppc_vsr[i][0], 8);
        linux_put_value(process, data, vsx + i * 8u, e->ppc_vsr[i][1], 8);
        linux_put_value(process, data, vr + i * 16u, e->ppc_vsr[i + 32u][first], 8);
        linux_put_value(process, data, vr + i * 16u + 8u, e->ppc_vsr[i + 32u][first ^ 1u], 8);
    }
    linux_put_value(process, data, f.fpu + 256u, e->ppc_fpscr, 8);
    linux_put_value(process, data, f.machine + 32u * width, resume, width);
    linux_put_value(process, data, f.machine + 35u * width, e->ppc.ctr, width);
    linux_put_value(process, data, f.machine + 36u * width, e->ppc.lr, width);
    linux_put_value(process, data, f.machine + 37u * width, e->ppc.xer, width);
    linux_put_value(process, data, f.machine + 38u * width, e->ppc.cr, width);
    linux_put_value(process, data, f.code, UINT32_C(0x380000ac), 4); /* li r0,172; sc */
    linux_put_value(process, data, f.code + 4u, UINT32_C(0x44000002), 4);
}

static void tux_ppc_restore(xxemul_linux_process *process, const uint8_t *data, tux_frame f)
{
    xxemul *e = process->emulator;
    const unsigned width = process->is_64 ? 8u : 4u;
    const unsigned vr = f.fpu + (process->is_64 ? 280u : 272u);
    const unsigned vsx = process->is_64 ? vr + 544u : f.code + 16u;
    const unsigned first = process->big_endian ? 0u : 1u;
    unsigned i;
    for (i = 0; i < 32u; ++i) {
        e->ppc.gpr[i] = linux_load_value(process, data + f.machine + i * width, width);
        e->ppc_vsr[i][0] = linux_load_value(process, data + f.fpu + i * 8u, 8);
        e->ppc_vsr[i][1] = linux_load_value(process, data + vsx + i * 8u, 8);
        e->ppc_vsr[i + 32u][first] = linux_load_value(process, data + vr + i * 16u, 8);
        e->ppc_vsr[i + 32u][first ^ 1u] = linux_load_value(process, data + vr + i * 16u + 8u, 8);
    }
    e->ppc_fpscr = (uint32_t)linux_load_value(process, data + f.fpu + 256u, 8);
    e->ppc.pc = linux_load_value(process, data + f.machine + 32u * width, width);
    e->ppc.ctr = linux_load_value(process, data + f.machine + 35u * width, width);
    e->ppc.lr = linux_load_value(process, data + f.machine + 36u * width, width);
    e->ppc.xer = (uint32_t)linux_load_value(process, data + f.machine + 37u * width, width);
    e->ppc.cr = (uint32_t)linux_load_value(process, data + f.machine + 38u * width, width);
    e->mips64_reservation_valid = 0;
}
