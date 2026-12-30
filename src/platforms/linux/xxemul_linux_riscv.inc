/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* siginfo followed by ucontext. The first general-register slot contains
 * the resume PC. The F/D/Q union starts at a 16-byte boundary. */
static tux_frame tux_riscv_frame(int wide)
{
    static const tux_frame rv32 = {944, 0, 128, 288, 148, 416, 0};
    static const tux_frame rv64 = {1088, 0, 128, 304, 168, 560, 0};
    return wide ? rv64 : rv32;
}

static uint64_t tux_riscv_register(int wide, uint64_t value)
{
    return wide ? value : (uint64_t)(int64_t)(int32_t)value;
}

static void tux_riscv_save(const xxemul_linux_process *process, uint8_t *data, tux_frame f, uint64_t resume)
{
    const xxemul_riscv_state *r = &process->emulator->riscv;
    const unsigned width = process->is_64 ? 8u : 4u;
    unsigned i;
    for (i = 0; i < 32u; ++i) {
        linux_put_value(process, data, f.machine + i * width, i ? r->x[i] : resume, width);
        linux_put_value(process, data, f.fpu + i * 8u, r->f[i], 8);
    }
    linux_put_value(process, data, f.fpu + 256u, r->fcsr, 4);
}

static void tux_riscv_restore(xxemul_linux_process *process, const uint8_t *data, tux_frame f)
{
    xxemul_riscv_state *r = &process->emulator->riscv;
    const unsigned width = process->is_64 ? 8u : 4u;
    unsigned i;
    r->pc = linux_load_value(process, data + f.machine, width);
    for (i = 0; i < 32u; ++i) {
        if (i) r->x[i] = tux_riscv_register(process->is_64, linux_load_value(process, data + f.machine + i * width, width));
        r->f[i] = linux_load_value(process, data + f.fpu + i * 8u, 8);
    }
    r->fcsr = (uint32_t)linux_load_value(process, data + f.fpu + 256u, 4) & 255u;
    r->reservation_size = 0;
}
