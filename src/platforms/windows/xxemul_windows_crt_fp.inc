/* SPDX-License-Identifier: MIT */

enum {
    WIN_CRT_FP_EXCEPTIONS = 0x0008001fu,
    WIN_CRT_FP_ROUNDING = 0x00000300u,
    WIN_CRT_FP_PRECISION = 0x00030000u,
    WIN_CRT_FP_AFFINE = 0x00040000u,
    WIN_CRT_FP_DENORMAL = 0x03000000u
};

static const uint32_t win_crt_fp_exception_bits[] = {0x10u, 0x80000u, 8u, 4u, 2u, 1u};

static uint32_t win_crt_fp_flags(unsigned flags)
{
    uint32_t result = 0u;
    for (unsigned i = 0u; i < sizeof(win_crt_fp_exception_bits) / sizeof(*win_crt_fp_exception_bits); ++i)
        if (flags & (1u << i)) result |= win_crt_fp_exception_bits[i];
    return result;
}

static unsigned win_crt_fp_raw_flags(uint32_t flags)
{
    unsigned result = 0u;
    for (unsigned i = 0u; i < sizeof(win_crt_fp_exception_bits) / sizeof(*win_crt_fp_exception_bits); ++i)
        if (flags & win_crt_fp_exception_bits[i]) result |= 1u << i;
    return result;
}

static uint32_t win_crt_control87(xxemul *emulator, uint32_t value, uint32_t mask)
{
    static const uint32_t x87_precision[] = {0x20000u, 0u, 0x10000u, 0u};
    static const unsigned x87_precision_bits[] = {0x300u, 0x200u, 0u, 0u};
    static const uint32_t sse_denormal[] = {0u, 0x2000000u, 0x3000000u, 0x1000000u};
    static const unsigned sse_denormal_bits[] = {0u, 0x8040u, 0x0040u, 0x8000u};
    const unsigned x87 = emulator->x87_control, sse = emulator->x86_mxcsr;
    const uint32_t shared_mask = WIN_CRT_FP_ROUNDING | WIN_CRT_FP_EXCEPTIONS;
    const uint32_t x87_mask = mask & (shared_mask | WIN_CRT_FP_PRECISION | WIN_CRT_FP_AFFINE);
    const uint32_t sse_mask = mask & (shared_mask | WIN_CRT_FP_DENORMAL);
    uint32_t x87_flags = win_crt_fp_flags(x87) | ((x87 & 0x0c00u) >> 2u) |
        x87_precision[(x87 >> 8u) & 3u] | ((x87 & 0x1000u) ? WIN_CRT_FP_AFFINE : 0u);
    uint32_t sse_flags = win_crt_fp_flags(sse >> 7u) | ((sse & 0x6000u) >> 5u) |
        sse_denormal[((sse >> 6u) & 1u) | ((sse >> 14u) & 2u)];
    if (x87_mask) {
        x87_flags = (x87_flags & ~x87_mask) | (value & x87_mask);
        unsigned word = (x87 & ~0x1f3fu) | win_crt_fp_raw_flags(x87_flags) |
            ((x87_flags & WIN_CRT_FP_ROUNDING) << 2u) |
            x87_precision_bits[(x87_flags & WIN_CRT_FP_PRECISION) >> 16u] |
            ((x87_flags & WIN_CRT_FP_AFFINE) ? 0x1000u : 0u);
        if (!(x87_mask & WIN_CRT_FP_PRECISION)) word = (word & ~0x300u) | (x87 & 0x300u);
        emulator->x87_control = (uint16_t)word;
    }
    if (sse_mask) {
        sse_flags = (sse_flags & ~sse_mask) | (value & sse_mask);
        const uint32_t word = (sse & ~0xffc0u) | (win_crt_fp_raw_flags(sse_flags) << 7u) |
            ((sse_flags & WIN_CRT_FP_ROUNDING) << 5u) |
            sse_denormal_bits[(sse_flags & WIN_CRT_FP_DENORMAL) >> 24u];
        if (word != sse) emulator->x86_mxcsr = word & ~UINT32_C(0x3f);
    }
    return x87_flags | sse_flags | (((x87_flags ^ sse_flags) & shared_mask) ? UINT32_C(0x80000000) : 0u);
}

static void win_crt_raise_x87(xxemul *emulator, uint16_t flags)
{
    emulator->x87_status |= flags;
    if (flags & (uint16_t)~emulator->x87_control & 0x3fu) emulator->x87_status |= 0x8080u;
}

static xxemul_status win_crt_ftol(xxemul *emulator, uint64_t *result)
{
    if (!emulator->x87_depth) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (emulator->x87_is_int[0]) {
        *result = emulator->x87_int_val[0];
    } else {
        double input = emulator->x87_stack[0];
        const double limit = 9223372036854775808.0;
        if (!(input >= -limit && input < limit)) {
            win_crt_raise_x87(emulator, 1u);
            *result = UINT64_C(0x8000000000000000);
        } else {
            int64_t integer = (int64_t)input;
            if ((double)integer != input) win_crt_raise_x87(emulator, 0x20u);
            *result = (uint64_t)integer;
        }
    }
    (void)xxemul_x87_pop(emulator);
    xxemul_x87_commit_numeric(emulator);
    emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(*result >> 32u);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_fp_math(xxemul_windows *process, const char *name, const uint64_t *arguments)
{
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    xxemul *emulator = process->emulator;
    const int power = strcmp(name, "_CIpow") == 0;
    const int scale = strcmp(name, "ldexp") == 0;
    double input, exponent = 0.0;
    if (power) {
        if (emulator->x87_depth < 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        input = emulator->x87_stack[1];
        exponent = emulator->x87_stack[0];
    } else {
        if (emulator->x87_depth == 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        const uint64_t bits = ((uint64_t)(uint32_t)arguments[1] << 32u) | (uint32_t)arguments[0];
        memcpy(&input, &bits, sizeof(input));
    }
    fenv_t host_environment;
    const int saved_errno = errno;
    if (feholdexcept(&host_environment) != 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (fesetround(rounding[(emulator->x87_control >> 10u) & 3u]) != 0) {
        (void)fesetenv(&host_environment);
        errno = saved_errno;
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    errno = 0;
    double value = power ? pow(input, exponent) : scale ? ldexp(input, (int32_t)arguments[2]) : floor(input);
    const int math_errno = errno;
    const int exceptions = fetestexcept(FE_ALL_EXCEPT);
    (void)fesetenv(&host_environment);
    errno = saved_errno;
    uint16_t flags = (exceptions & FE_INVALID ? 1u : 0u) | (exceptions & FE_DIVBYZERO ? 4u : 0u) |
        (exceptions & FE_OVERFLOW ? 8u : 0u) | (exceptions & FE_UNDERFLOW ? 0x10u : 0u) |
        (exceptions & FE_INEXACT ? 0x20u : 0u);
    if (fpclassify(input) == FP_SUBNORMAL || (power && fpclassify(exponent) == FP_SUBNORMAL)) flags |= 2u;
    win_crt_raise_x87(emulator, flags);
    if (power) {
        (void)xxemul_x87_pop(emulator);
        (void)xxemul_x87_pop(emulator);
    }
    xxemul_status status = xxemul_x87_push(emulator, value);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_x87_commit_numeric(emulator);

    if (power && (math_errno == EDOM || (flags & 1u))) return win_crt_errno(process, 33u);
    if ((power && (math_errno == ERANGE || (flags & 0x1cu))) ||
        (scale && isfinite(input) && input != 0.0 && (flags & 8u || value == 0.0)))
        return win_crt_errno(process, 34u);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_fp_call(xxemul_windows *process, const char *name, const uint64_t *arguments, uint64_t *result)
{
    xxemul *emulator = process->emulator;
    if (emulator->arch != XXEMUL_ARCH_X86) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (strcmp(name, "_isnan") == 0) {
        const uint64_t bits = win_word_size(emulator) == 8u ? win_le64(emulator->x86.xmm[0])
            : ((uint64_t)(uint32_t)arguments[1] << 32u) | (uint32_t)arguments[0];
        /* Classify by encoding even for signaling NaNs, without floating-point side effects. */
        *result = (bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000) &&
                  (bits & UINT64_C(0x000fffffffffffff)) != 0u;
        return XXEMUL_STATUS_OK;
    }
    if (win_word_size(emulator) != 4u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (strcmp(name, "_control87") == 0) {
        *result = win_crt_control87(emulator, (uint32_t)arguments[0], (uint32_t)arguments[1]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_clearfp") == 0) {
        *result = win_crt_fp_flags(emulator->x87_status | emulator->x86_mxcsr);
        emulator->x87_status &= (uint16_t)~UINT16_C(0x80ff);
        emulator->x86_mxcsr &= ~UINT32_C(0x3f);
        return XXEMUL_STATUS_OK;
    }
    if (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x3fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* _ftol and the _CI* math helpers read the x87 numeric cache (x87_depth /
     * x87_stack), which is rebuilt lazily from the authoritative raw/tag model
     * only by numeric instructions. A CRT FP helper is an API call, not a
     * numeric instruction, so the cache can still be invalidated (x87_depth==0)
     * from the last arithmetic op (e.g. FADDP via the extended path sets it to
     * 0). Rebuild it here, or _ftol on a live but uncached stack wrongly aborts
     * (MSVC 6.0 /MD builds: fldz/fild/faddp accumulate, then call _ftol). */
    xxemul_x87_prepare_numeric(emulator);
    if (strcmp(name, "_ftol") == 0) return win_crt_ftol(emulator, result);
    return win_crt_fp_math(process, name, arguments);
}
