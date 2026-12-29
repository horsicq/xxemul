/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static int bsd_avx_signal(const xxemul_linux_process *process)
{
    return XXEMUL_ENABLE_X86 && USE_EXTRA_OPCODES && process->emulator->arch == XXEMUL_ARCH_X86;
}

/* FreeBSD's mc_xfpustate is the XSAVE area AFTER its 512-byte legacy part:
 * a standard 64-byte header, followed by YMM_Hi128 at offset 64. AVX frames
 * reserve 0x600 bytes: the extension at 0x440 follows the ucontext and ends
 * at 0x580, below the amd64 red zone. */
static int freebsd_avx_save(xxemul_linux_process *process, uint64_t mctx, uint64_t address)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    uint8_t extra[320] = {0};
    if (!bsd_avx_signal(process)) return 1;
    linux_put_value(process, extra, 0u, 7u, 8u);
    memcpy(extra + 64u, process->emulator->x86.ymm_hi, process->is_64 ? 256u : 128u);
    return linux_guest_write(process, address, extra, sizeof(extra)) &&
           linux_guest_store(process, mctx + (process->is_64 ? 144u : 92u), 4u, 4u) && /* _MC_HASFPXSTATE */
           linux_guest_store(process, mctx + (process->is_64 ? 752u : 616u), width, address) &&
           linux_guest_store(process, mctx + (process->is_64 ? 760u : 620u), width, sizeof(extra));
}

static unsigned freebsd_avx_restore(xxemul_linux_process *process, uint64_t mctx)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    uint64_t flags, address, length, present;
    uint8_t header[64], upper[256] = {0};
    unsigned i;
    if (!bsd_avx_signal(process)) return 0;
    if (!linux_guest_value(process, mctx + (process->is_64 ? 144u : 92u), 4u, &flags)) return LINUX_EFAULT;
    if (flags & 4u) {
        if (!linux_guest_value(process, mctx + (process->is_64 ? 752u : 616u), width, &address) ||
            !linux_guest_value(process, mctx + (process->is_64 ? 760u : 620u), width, &length)) return LINUX_EFAULT;
        if (length < sizeof(header) || length > 320u) return LINUX_EINVAL;
        if (address > UINT64_MAX - length || !linux_guest_read(process, address, header, sizeof(header))) return LINUX_EFAULT;
        present = linux_load_value(process, header, 8u);
        if (present & ~UINT64_C(7)) return LINUX_EINVAL;
        for (i = 8u; i < sizeof(header); ++i) if (header[i]) return LINUX_EINVAL;
        if (present & 4u) {
            if (length != 320u) return LINUX_EINVAL;
            if (!linux_guest_read(process, address + 64u, upper, process->is_64 ? 256u : 128u)) return LINUX_EFAULT;
        }
    }
    memcpy(process->emulator->x86.ymm_hi, upper, process->is_64 ? 256u : 128u);
    return 0;
}

/* The local sources do not establish NetBSD's _UC_XSAVE or OpenBSD's extended
 * savefpu layout. Keep a private trailer instead, referenced from software
 * bytes in FXSAVE. No ABI XSAVE flag is advertised. Each frame owns its bytes:
 * nesting, longjmp and save/load need no host-side context list or cleanup. */
#define BSD_AVX_PRIVATE UINT64_C(0x31564d4d59445342)

static int bsd_avx_save_private(xxemul_linux_process *process, uint64_t fx, uint64_t address)
{
    if (!bsd_avx_signal(process)) return 1;
    return linux_guest_write(process, address, process->emulator->x86.ymm_hi, process->is_64 ? 256u : 128u) &&
           linux_guest_store(process, fx + 464u, 8u, BSD_AVX_PRIVATE) &&
           linux_guest_store(process, fx + 472u, 8u, address);
}

static int bsd_avx_restore_private(xxemul_linux_process *process, const uint8_t fx[512], xxemul_x86_state *x)
{
    uint8_t upper[256];
    if (!bsd_avx_signal(process) || linux_load_value(process, fx + 464u, 8u) != BSD_AVX_PRIVATE) return 1;
    if (!linux_guest_read(process, linux_load_value(process, fx + 472u, 8u), upper, process->is_64 ? 256u : 128u)) return 0;
    memcpy(x->ymm_hi, upper, process->is_64 ? 256u : 128u);
    return 1;
}
