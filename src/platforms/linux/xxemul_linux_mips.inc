/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "../../xxemul_mips_fcsr_bits.h"

/* The rt frame begins with the argument save area and two code words,
 * then siginfo and ucontext. o32 and n64 both save 64-bit general registers
 * but place PC, HI, LO and FCSR at different offsets in mcontext. */
static tux_frame tux_mips_frame(int wide)
{
    static const tux_frame o32 = {912, 24, 152, 176, 768, 448, 896};
    static const tux_frame n64 = {944, 24, 152, 192, 792, 448, 920};
    return wide ? n64 : o32;
}

static void tux_mips_save(const xxemul_linux_process *process, uint8_t *data, tux_frame f, uint64_t resume)
{
    const xxemul *e = process->emulator;
    const int wide = process->is_64;
    const unsigned gp = f.machine + (wide ? 0u : 16u);
    unsigned i;
    for (i = 0; i < 32u; ++i) {
        const uint64_t value = wide ? e->mips64.gpr[i] : (uint64_t)(int64_t)(int32_t)e->mips.gpr[i];
        linux_put_value(process, data, gp + i * 8u, value, 8);
        if (wide) linux_put_value(process, data, f.fpu + i * 8u, e->mips64_fpr[i], 8);
        else if (!(i & 1u)) /* FR=0 stores a double in each even/odd pair. */
            linux_put_value(process, data, f.fpu + i * 8u, e->mips_fpr[i] | (uint64_t)e->mips_fpr[i + 1u] << 32, 8);
    }
    linux_put_value(process, data, f.machine + (wide ? 576u : 8u), resume, 8);
    linux_put_value(process, data, f.machine + (wide ? 512u : 552u), wide ? e->mips64.hi : e->mips.hi, 8);
    linux_put_value(process, data, f.machine + (wide ? 544u : 560u), wide ? e->mips64.lo : e->mips.lo, 8);
    linux_put_value(process, data, f.machine + (wide ? 584u : 532u), mips_fcsr_read(e), 4);
    linux_put_value(process, data, f.machine + (wide ? 588u : 540u), 1u, 4); /* used_math */
    linux_put_value(process, data, f.mask + 8u, process->threads[process->thread_current].mips_sigmask_high, 8);
    /* A signal can arrive between a branch and its delay slot. Keep
     * the outstanding target just beyond ucontext for that case. */
    linux_put_value(process, data, f.code, wide ? e->mips64_delay_pending : e->mips_delay_pending, 4);
    linux_put_value(process, data, f.code + 8u, wide ? e->mips64_branch_target : e->mips_branch_target, 8);
}

static void tux_mips_enter(xxemul_linux_process *process, tux_frame f, uint64_t base, unsigned sig, uint64_t handler)
{
    xxemul *e = process->emulator;
    /* t9 supplies the global-pointer setup of position-independent code. */
    if (process->is_64) {
        e->mips64.gpr[4] = sig;
        e->mips64.gpr[5] = base + f.info;
        e->mips64.gpr[6] = base + f.context;
        e->mips64.gpr[25] = e->mips64.pc = handler;
        e->mips64.gpr[29] = base;
        e->mips64.gpr[31] = linux_sigreturn_trampoline(process);
        e->mips64_delay_pending = e->mips64_reservation_valid = 0;
    } else {
        e->mips.gpr[4] = sig;
        e->mips.gpr[5] = (uint32_t)base + f.info;
        e->mips.gpr[6] = (uint32_t)base + f.context;
        e->mips.gpr[25] = e->mips.pc = (uint32_t)handler;
        e->mips.gpr[29] = (uint32_t)base;
        e->mips.gpr[31] = (uint32_t)linux_sigreturn_trampoline(process);
        e->mips_delay_pending = e->mips_reservation_valid = 0;
    }
}

static void tux_mips_restore(xxemul_linux_process *process, const uint8_t *data, tux_frame f)
{
    xxemul *e = process->emulator;
    const int wide = process->is_64;
    const unsigned gp = f.machine + (wide ? 0u : 16u);
    const int delayed = linux_load_value(process, data + f.code, 4) != 0;
    const uint64_t target = linux_load_value(process, data + f.code + 8u, 8);
    unsigned i;
    for (i = 0; i < 32u; ++i) {
        const uint64_t value = i ? linux_load_value(process, data + gp + i * 8u, 8) : 0;
        const uint64_t fp = linux_load_value(process, data + f.fpu + i * 8u, 8);
        if (wide) {
            e->mips64.gpr[i] = value;
            e->mips64_fpr[i] = fp;
        } else {
            e->mips.gpr[i] = (uint32_t)value;
            if (!(i & 1u)) {
                e->mips_fpr[i] = (uint32_t)fp;
                e->mips_fpr[i + 1u] = (uint32_t)(fp >> 32);
            }
        }
    }
    if (wide) {
        e->mips64.pc = linux_load_value(process, data + f.machine + 576u, 8);
        e->mips64.hi = linux_load_value(process, data + f.machine + 512u, 8);
        e->mips64.lo = linux_load_value(process, data + f.machine + 544u, 8);
        e->mips64_delay_pending = delayed;
        e->mips64_branch_target = target;
        e->mips64_reservation_valid = 0;
    } else {
        e->mips.pc = (uint32_t)linux_load_value(process, data + f.machine + 8u, 8);
        e->mips.hi = (uint32_t)linux_load_value(process, data + f.machine + 552u, 8);
        e->mips.lo = (uint32_t)linux_load_value(process, data + f.machine + 560u, 8);
        e->mips_delay_pending = delayed;
        e->mips_branch_target = (uint32_t)target;
        e->mips_reservation_valid = 0;
    }
    mips_fcsr_write(e, (uint32_t)linux_load_value(process, data + f.machine + (wide ? 584u : 532u), 4));
    freebsd_self(process)->mips_sigmask_high = linux_load_value(process, data + f.mask + 8u, 8);
}
