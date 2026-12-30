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

static uint32_t win_crt_control87(xxemul *emulator, uint32_t value, uint32_t mask,
                                  int use_x87, int use_sse, uint32_t *x87_result, uint32_t *sse_result)
{
    static const uint32_t x87_precision[] = {0x20000u, 0u, 0x10000u, 0u};
    static const unsigned x87_precision_bits[] = {0x300u, 0x200u, 0u, 0u};
    static const uint32_t sse_denormal[] = {0u, 0x2000000u, 0x3000000u, 0x1000000u};
    static const unsigned sse_denormal_bits[] = {0u, 0x8040u, 0x0040u, 0x8000u};
    const unsigned x87 = emulator->x87_control, sse = emulator->x86_mxcsr;
    const uint32_t shared_mask = WIN_CRT_FP_ROUNDING | WIN_CRT_FP_EXCEPTIONS;
    const uint32_t x87_mask = use_x87 ? mask & (shared_mask | WIN_CRT_FP_PRECISION | WIN_CRT_FP_AFFINE) : 0u;
    const uint32_t sse_mask = use_sse ? mask & (shared_mask | WIN_CRT_FP_DENORMAL) : 0u;
    uint32_t x87_flags = win_crt_fp_flags(x87) | ((x87 & 0x0c00u) >> 2u) |
        x87_precision[(x87 >> 8u) & 3u] | ((x87 & 0x1000u) ? WIN_CRT_FP_AFFINE : 0u);
    uint32_t sse_flags = win_crt_fp_flags(sse >> 7u) | ((sse & 0x6000u) >> 5u) |
        sse_denormal[((sse >> 6u) & 1u) | ((sse >> 14u) & 2u)];
    if (x87_mask) {
        x87_flags = (x87_flags & ~x87_mask) | (value & x87_mask);
        if ((x87_flags & WIN_CRT_FP_PRECISION) == WIN_CRT_FP_PRECISION) x87_flags &= ~UINT32_C(0x10000);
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
    if (x87_result) *x87_result = x87_flags;
    if (sse_result) *sse_result = sse_flags;
    if (!use_x87) return sse_flags;
    if (!use_sse) return x87_flags;
    return x87_flags | sse_flags | (((x87_flags ^ sse_flags) & shared_mask) ? UINT32_C(0x80000000) : 0u);
}

static void win_crt_raise_x87(xxemul *emulator, uint16_t flags)
{
    emulator->x87_status |= flags;
    if (flags & (uint16_t)~emulator->x87_control & 0x3fu) emulator->x87_status |= 0x8080u;
}

#if XXEMUL_ENABLE_X86
/* Use all 64 significand bits before truncating a value near an integer. */
static xxemul_status win_crt_ftol(xxemul *emulator, uint64_t *result)
{
    const xxemul_status status = xxemul_x87_pop_truncated(emulator, result);
    if (status != XXEMUL_STATUS_OK) return status;
    emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(*result >> 32u);
    return XXEMUL_STATUS_OK;
}
#endif

typedef enum win_math_type {
    WIN_MATH_END, WIN_MATH_I32, WIN_MATH_I64, WIN_MATH_F32, WIN_MATH_F64, WIN_MATH_PTR
} win_math_type;

typedef struct win_math_signature {
    win_math_type result, args[6];
} win_math_signature;

#define MATH_SIG(out, ...) {WIN_MATH_##out, {__VA_ARGS__}}
#define F32 WIN_MATH_F32
#define F64 WIN_MATH_F64
#define I32 WIN_MATH_I32
#define I64 WIN_MATH_I64
#define PTR WIN_MATH_PTR
static const win_math_signature win_math_signatures[] = {
    [WIN_MATH_D1] = MATH_SIG(F64, F64),
    [WIN_MATH_D2] = MATH_SIG(F64, F64, F64),
    [WIN_MATH_D3] = MATH_SIG(F64, F64, F64, F64),
    [WIN_MATH_DI] = MATH_SIG(F64, F64, I32),
    [WIN_MATH_DIL] = MATH_SIG(F64, F64, I32),
    [WIN_MATH_ID] = MATH_SIG(F64, I32, F64),
    [WIN_MATH_F1] = MATH_SIG(F32, F32),
    [WIN_MATH_F2] = MATH_SIG(F32, F32, F32),
    [WIN_MATH_F3] = MATH_SIG(F32, F32, F32, F32),
    [WIN_MATH_FI] = MATH_SIG(F32, F32, I32),
    [WIN_MATH_FIL] = MATH_SIG(F32, F32, I32),
    [WIN_MATH_DM] = MATH_SIG(F64, F64, PTR),
    [WIN_MATH_FM] = MATH_SIG(F32, F32, PTR),
    [WIN_MATH_DX] = MATH_SIG(F64, F64, PTR),
    [WIN_MATH_FX] = MATH_SIG(F32, F32, PTR),
    [WIN_MATH_DQ] = MATH_SIG(F64, F64, F64, PTR),
    [WIN_MATH_FQ] = MATH_SIG(F32, F32, F32, PTR),
    [WIN_MATH_DN] = MATH_SIG(F64, PTR),
    [WIN_MATH_FN] = MATH_SIG(F32, PTR),
    [WIN_MATH_DJ] = MATH_SIG(I32, F64),
    [WIN_MATH_FJ] = MATH_SIG(I32, F32),
    [WIN_MATH_CABS] = MATH_SIG(F64, F64, F64),
    [WIN_MATH_DL] = MATH_SIG(I32, F64),
    [WIN_MATH_FL] = MATH_SIG(I32, F32),
    [WIN_MATH_DW] = MATH_SIG(I64, F64),
    [WIN_MATH_FW] = MATH_SIG(I64, F32),
    [WIN_MATH_ISNAN] = MATH_SIG(I32, F64),
    [WIN_MATH_ISNANF] = MATH_SIG(I32, F32),
    [WIN_MATH_FINITE] = MATH_SIG(I32, F64),
    [WIN_MATH_FINITEF] = MATH_SIG(I32, F32),
    [WIN_MATH_FPCLASS] = MATH_SIG(I32, F64),
    [WIN_MATH_FPCLASSF] = MATH_SIG(I32, F32),
    [WIN_MATH_CLASS] = MATH_SIG(I32, F64),
    [WIN_MATH_CLASSF] = MATH_SIG(I32, F32),
    [WIN_MATH_SIGN] = MATH_SIG(I32, F64),
    [WIN_MATH_SIGNF] = MATH_SIG(I32, F32),
    [WIN_MATH_TEST] = MATH_SIG(I32, PTR),
    [WIN_MATH_TESTF] = MATH_SIG(I32, PTR),
    [WIN_MATH_ABS] = MATH_SIG(I32, I32),
    [WIN_MATH_ABSW] = MATH_SIG(I64, I64),
    [WIN_MATH_DIV] = MATH_SIG(I64, I32, I32),
    [WIN_MATH_DIVW] = MATH_SIG(I64, I64, I64)
};
#undef MATH_SIG
#undef F32
#undef F64
#undef I32
#undef I64
#undef PTR

static double win_math_double(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static float win_math_float(uint64_t bits)
{
    const uint32_t low = (uint32_t)bits;
    float value;
    memcpy(&value, &low, sizeof(value));
    return value;
}

static uint64_t win_math_double_bits(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(value));
    return bits;
}

static uint64_t win_math_float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(value));
    return bits;
}

static int win_math_is_fp(win_math_type type)
{
    return type == WIN_MATH_F32 || type == WIN_MATH_F64;
}

static int win_math_hidden_result(const xxemul *e, win_math_kind kind)
{
    if (kind == WIN_MATH_DIV) return e->arch == XXEMUL_ARCH_ARM && win_word_size(e) == 4u;
    return kind == WIN_MATH_DIVW && e->mode != XXEMUL_MODE_ARM_A64;
}

static int win_math_preserves_xmm_upper(const win_api *api)
{
    const char *name = api->math->name;
    if (win_math_msvcrt(api->module)) return strcmp(name, "sqrt") == 0;
    /* These scalar UCRT paths keep the high lanes from XMM0. Other paths
     * use caller-saved scratch lanes, which the thunk initializes to zero. */
    return strcmp(name, "fabs") == 0 || strcmp(name, "floor") == 0 || strcmp(name, "floorf") == 0 ||
           strcmp(name, "ceil") == 0 || strcmp(name, "ceilf") == 0;
}

static xxemul_status win_math_read(xxemul_windows *process, const win_crt_math *math,
                                  const win_math_signature *signature, uint64_t *args, uint64_t *hidden)
{
    xxemul *e = process->emulator;
    const unsigned word = win_word_size(e);
    const int arm = e->arch == XXEMUL_ARCH_ARM;
    const unsigned indirect = (unsigned)win_math_hidden_result(e, math->kind);
    unsigned integer = 0u, vector = 0u;
    if (!arm && word == 8u && math->kind == WIN_MATH_CABS) {
        uint64_t address;
        uint8_t bytes[16];
        /* AMD64 passes the 16-byte complex argument through RCX. */
        if (!win_get_arg(process, 0u, &address) || !win_read(process, address, bytes, sizeof(bytes)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        args[0] = win_le64(bytes);
        args[1] = win_le64(bytes + 8u);
        return XXEMUL_STATUS_OK;
    }
    if (indirect && !win_get_arg(process, (uint8_t)integer++, hidden))
        return XXEMUL_STATUS_ADDRESS_FAULT;

    for (unsigned i = 0u; i < sizeof(signature->args) / sizeof(*signature->args) &&
         signature->args[i] != WIN_MATH_END; ++i) {
        const win_math_type type = signature->args[i];
        const int fp = win_math_is_fp(type);
        const int wide = type == WIN_MATH_F64 || type == WIN_MATH_I64;
        if (math->abi == WIN_MATH_X87) {
#if XXEMUL_ENABLE_X86
            double value;
            const unsigned slot = signature->args[1] == WIN_MATH_END ? 0u : 1u - i;
            if (!xxemul_x87_read_double(e, slot, &value)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            args[i] = win_math_double_bits(value);
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        } else if (fp && (arm || word == 8u || math->abi == WIN_MATH_SSE)) {
            const uint8_t *bytes;
            if (!arm) bytes = e->x86.xmm[i];
            else if (word == 8u) bytes = e->arm.v[vector++];
            else {
                if (wide) vector = (vector + 1u) & ~1u;
                /* ARM32 packs D0 and D1, or S0 through S3, in v[0]. */
                bytes = e->arm.v[vector / 4u] + (vector % 4u) * 4u;
                vector += wide ? 2u : 1u;
            }
            args[i] = wide ? win_le64(bytes) : win_le32(bytes);
        } else {
            if (!arm && word == 8u) integer = i + indirect;
            if (arm && word == 4u && wide) integer = (integer + 1u) & ~1u;
            if (!win_get_arg(process, (uint8_t)integer++, &args[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (word == 4u && wide) {
                uint64_t high;
                if (!win_get_arg(process, (uint8_t)integer++, &high)) return XXEMUL_STATUS_ADDRESS_FAULT;
                args[i] |= high << 32u;
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_math_write(xxemul_windows *process, const win_api *api,
                                   const win_math_signature *signature, uint64_t value,
                                   uint64_t second, uint64_t hidden, uint64_t *result)
{
    xxemul *e = process->emulator;
    const win_crt_math *math = api->math;
    const unsigned word = win_word_size(e);
    const int arm = e->arch == XXEMUL_ARCH_ARM;
    const win_math_type type = signature->result;
    if (win_math_hidden_result(e, math->kind)) {
        uint8_t bytes[16];
        if (math->kind == WIN_MATH_DIVW) {
            win_put64(bytes, value);
            win_put64(bytes + 8u, second);
        } else win_put64(bytes, value);
        if (!win_write(process, hidden, bytes, math->kind == WIN_MATH_DIVW ? 16u : 8u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        value = hidden;
    } else if (win_math_is_fp(type)) {
        if (!arm && word == 4u && math->abi != WIN_MATH_SSE) {
#if XXEMUL_ENABLE_X86
            /* The unary _CI routines replace ST(0). Binary _CI routines
             * consume both arguments and leave the result in the old ST(1). */
            if (math->abi == WIN_MATH_X87 && signature->args[1] == WIN_MATH_END)
                e->x87_top = (uint8_t)((e->x87_top + 1u) & 7u);
            xxemul_x87_write_double(e, win_math_double(value), math->abi == WIN_MATH_X87 && signature->args[1] != WIN_MATH_END);
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        } else {
            uint8_t *bytes = arm ? e->arm.v[0] : e->x86.xmm[0];
            if (word == 8u && (arm || !win_math_preserves_xmm_upper(api))) memset(bytes, 0, 16u);
            if (type == WIN_MATH_F32) win_put32(bytes, (uint32_t)value);
            else win_put64(bytes, value);
        }
        if (!arm) *result = e->x86.gpr[XXEMUL_X86_RAX];
        return XXEMUL_STATUS_OK;
    } else if (type == WIN_MATH_I64 && word == 4u) {
        if (arm) e->arm.gpr[1] = (uint32_t)(value >> 32u);
        else e->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(value >> 32u);
    } else if (math->kind == WIN_MATH_DIVW) e->arm.gpr[1] = second;
    if (type == WIN_MATH_I32) value = (uint32_t)value;
    if (arm) e->arm.gpr[0] = word == 4u ? (uint32_t)value : value;
    *result = value;
    return XXEMUL_STATUS_OK;
}

static uint64_t win_math_sign_mask(int single)
{
    return single ? UINT64_C(0x80000000) : UINT64_C(0x8000000000000000);
}

static uint64_t win_math_inf_bits(int single)
{
    return single ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
}

/* The Windows classification routines classify the IEEE encoding, including
 * signaling NaNs. They must work even when FP traps are enabled. */
static int win_math_class(uint64_t bits, int single)
{
    const uint64_t abs_bits = bits & (win_math_sign_mask(single) - 1u);
    const uint64_t inf = win_math_inf_bits(single);
    if (abs_bits >= inf) return abs_bits == inf ? 1 : 2;
    if (!abs_bits) return 0;
    return abs_bits < (single ? UINT64_C(0x00800000) : UINT64_C(0x0010000000000000)) ? -2 : -1;
}

static int win_math_classify(win_math_kind kind, uint64_t bits, int single)
{
    const int classification = win_math_class(bits, single);
    const int negative = (bits & win_math_sign_mask(single)) != 0u;
    switch (kind) {
        case WIN_MATH_ISNAN: case WIN_MATH_ISNANF: return classification == 2;
        case WIN_MATH_FINITE: case WIN_MATH_FINITEF: return classification <= 0;
        case WIN_MATH_SIGN: case WIN_MATH_SIGNF: return negative;
        case WIN_MATH_FPCLASS: case WIN_MATH_FPCLASSF:
            if (classification == 2)
                return (bits & (single ? UINT64_C(0x00400000) : UINT64_C(0x0008000000000000))) ? 2 : 1;
            if (classification == 1) return negative ? 4 : 0x200;
            if (classification == -1) return negative ? 8 : 0x100;
            if (classification == -2) return negative ? 0x10 : 0x80;
            return negative ? 0x20 : 0x40;
        default: return classification;
    }
}

static xxemul_status win_math_integer(xxemul_windows *process, const win_api *api, const win_math_signature *signature, uint64_t *result)
{
    const win_math_kind kind = api->math->kind;
    uint64_t args[3] = {0}, hidden = 0u, value, second = 0u;
    xxemul_status status = win_math_read(process, api->math, signature, args, &hidden);
    if (status != XXEMUL_STATUS_OK) return status;
    if (kind == WIN_MATH_ABS || kind == WIN_MATH_ABSW) {
        const uint64_t sign = kind == WIN_MATH_ABS ? UINT64_C(0x80000000) : UINT64_C(0x8000000000000000);
        value = args[0] & sign ? 0u - args[0] : args[0];
    } else if (kind == WIN_MATH_DIV || kind == WIN_MATH_DIVW) {
        const int wide = kind == WIN_MATH_DIVW;
        const int64_t left = wide ? (int64_t)args[0] : (int32_t)args[0];
        const int64_t right = wide ? (int64_t)args[1] : (int32_t)args[1];
        const int overflow = left == (wide ? INT64_MIN : INT32_MIN) && right == -1;
        if (!right || overflow) {
            xxemul *e = process->emulator;
            const int arm64 = e->arch == XXEMUL_ARCH_ARM && win_word_size(e) == 8u;
            const int i386_lldiv_overflow = overflow && wide && e->arch == XXEMUL_ARCH_X86 &&
                win_word_size(e) == 4u && win_math_ucrt(api->module);
            if (!arm64 && !i386_lldiv_overflow) {
                e->windows_exception_code = overflow ? UINT32_C(0xc0000095) : UINT32_C(0xc0000094);
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            /* AArch64 SDIV returns zero for a zero divisor and wraps MIN/-1.
             * The i386 UCRT's software 64-bit quotient also wraps. */
            value = overflow ? (uint64_t)left : 0u;
            second = overflow ? 0u : (uint64_t)left;
        } else {
            value = (uint64_t)(left / right);
            second = (uint64_t)(left % right);
        }
        if (!wide) value = (uint32_t)value | (second << 32u);
    } else {
        const int pointer = kind == WIN_MATH_TEST || kind == WIN_MATH_TESTF;
        const int single = signature->args[0] == WIN_MATH_F32 || kind == WIN_MATH_TESTF;
        if (pointer && !win_load(process, args[0], single ? 4u : 8u, &args[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
        value = (uint32_t)win_math_classify(kind, args[0], single);
    }
    return win_math_write(process, api, signature, value, second, hidden, result);
}

#if !defined(_WIN32) || !(defined(_M_X64) || defined(__x86_64__))
static uint16_t win_math_flags(int exceptions)
{
    return (uint16_t)((exceptions & FE_INVALID ? 1u : 0u) | (exceptions & FE_DIVBYZERO ? 4u : 0u) |
        (exceptions & FE_OVERFLOW ? 8u : 0u) | (exceptions & FE_UNDERFLOW ? 0x10u : 0u) |
        (exceptions & FE_INEXACT ? 0x20u : 0u));
}
#endif

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
/* The AMD64 Windows CRT performs its arithmetic on MXCSR. Run the actual
 * function with the guest flush settings so bit manipulations, intermediate
 * arithmetic and status all behave as they do on native Windows. */
#define WIN_MATH_NATIVE_MXCSR 1
#else
#define WIN_MATH_NATIVE_MXCSR 0
#endif

static uint16_t win_math_host_flags(void)
{
#if WIN_MATH_NATIVE_MXCSR
    return (uint16_t)(_mm_getcsr() & 0x3fu);
#else
    return win_math_flags(fetestexcept(FE_ALL_EXCEPT));
#endif
}

static uint16_t win_math_arm_flags(uint16_t flags)
{
    return (uint16_t)((flags & 1u) | ((flags & 0x3cu) >> 1u) | ((flags & 2u) << 6u));
}

typedef struct win_math_output {
    uint64_t bits, pointer_value;
    uint8_t pointer_index, pointer_size;
} win_math_output;

static uint32_t win_math_long_result(long value)
{
#if LONG_MAX > INT32_MAX
    if (value < INT32_MIN || value > INT32_MAX) {
        (void)feraiseexcept(FE_INVALID);
        return (uint32_t)INT32_MIN;
    }
#endif
    return (uint32_t)value;
}

static const char *win_math_host_name(const win_crt_math *math, char buffer[32])
{
    const char *name = math->name;
    if (math->abi == WIN_MATH_X87) return name + sizeof("_CI") - 1u;
    if (math->abi == WIN_MATH_SSE) {
        if (win_prefix(name, "__libm_sse2_")) return name + sizeof("__libm_sse2_") - 1u;
        name += sizeof("_libm_sse2_") - 1u;
        const size_t size = strlen(name) - (sizeof("_precise") - 1u);
        memcpy(buffer, name, size);
        buffer[size] = '\0';
        return buffer;
    }
    return name;
}

static int win_math_i386_nearest(const win_crt_math *math, int legacy)
{
    char buffer[32];
    if (math->abi == WIN_MATH_SSE && math->name[1] == '_') return 0;
    if (math->kind == WIN_MATH_TEXT) return legacy && !(math->host.text & WIN_TEXT_FORMAT);
    const char *name = win_math_host_name(math, buffer);
    /* The regular and precise i386 routines use nearest for these kernels.
     * The fast SSE entry points use the caller's SSE environment. */
    return strcmp(name, "cos") == 0 || strcmp(name, "sin") == 0 ||
        strcmp(name, "tan") == 0 || strcmp(name, "log") == 0 ||
        strcmp(name, "log10") == 0 || strcmp(name, "fmod") == 0 ||
        (math->abi != WIN_MATH_SSE && strcmp(name, "sqrt") == 0);
}

#if XXEMUL_ENABLE_X86
static uint64_t win_math_round_pc24(uint64_t bits)
{
    const unsigned exponent = (unsigned)(bits >> 52u) & 0x7ffu;
    unsigned discard = 29u;
    if (exponent == 0x7ffu) return bits;
    if (!exponent) {
        discard = 0u;
        uint64_t fraction = bits & UINT64_C(0x000fffffffffffff);
        while (fraction >= UINT64_C(0x1000000)) {
            ++discard;
            fraction >>= 1u;
        }
        if (!discard) return bits;
    }
    /* Keep the binary64 exponent range. Only the significand uses PC24. */
    const uint64_t halfway = UINT64_C(1) << (discard - 1u);
    return (bits + halfway - 1u + ((bits >> discard) & 1u)) & ~(halfway * 2u - 1u);
}

static void win_math_i386_pc24(const win_api *api, const uint64_t args[3], uint16_t control,
                               uint16_t *flags, win_math_output *out)
{
    char buffer[32];
    const char *name = win_math_host_name(api->math, buffer);
    const uint64_t magnitude = args[0] & UINT64_C(0x7fffffffffffffff);
    int round = 0;
    if (win_math_msvcrt(api->module)) {
        const int acos_call = strcmp(name, "acos") == 0;
        if ((acos_call || strcmp(name, "asin") == 0) && magnitude >= UINT64_C(0x0010000000000000) &&
            magnitude < UINT64_C(0x3ff0000000000000)) {
            /* The legacy inverse sine and cosine use PC24 for the
             * radicand and square root. FPATAN keeps full precision. */
            const double x = win_math_double(args[0]);
            const double left = win_math_double(win_math_round_pc24(win_math_double_bits(1.0 - x)));
            const double right = win_math_double(win_math_round_pc24(win_math_double_bits(1.0 + x)));
            const uint64_t radicand = win_math_round_pc24(win_math_double_bits(left * right));
            const double root = win_math_double(xxemul_x87_sqrt_double(radicand, control, flags));
            out->bits = win_math_double_bits(acos_call ? atan2(root, x) : atan2(x, root));
        }
        const uint64_t bessel = (api->math->kind == WIN_MATH_ID ? args[1] : args[0]) & UINT64_C(0x7fffffffffffffff);
        /* Small-argument Bessel results pass through the x87 polynomial.
         * The asymptotic branch above 7.5 keeps a full-width result. */
        round = strcmp(name, "pow") == 0 || (bessel <= UINT64_C(0x401e000000000000) &&
            (strcmp(name, "_j0") == 0 || strcmp(name, "_j1") == 0 ||
             strcmp(name, "_jn") == 0 || strcmp(name, "_y0") == 0));
    } else if (win_math_ucrt(api->module)) {
        const double x = win_math_double(args[0]);
        /* atan uses a separate x87 return path near zero and above
         * 0x434d02967c31cdb5, the upper cutoff measured on i386. */
        round = (strcmp(name, "atan") == 0 && (magnitude < UINT64_C(0x3e40000000000000) ||
                                               magnitude >= UINT64_C(0x434d02967c31cdb5))) ||
            strcmp(name, "atanh") == 0 || strcmp(name, "atanhl") == 0 ||
            strcmp(name, "fdim") == 0 || strcmp(name, "fdiml") == 0 ||
            ((strcmp(name, "lgamma") == 0 || strcmp(name, "lgammal") == 0) && x >= -2.0 && x <= 32.0);
    }
    if (round) {
        const uint64_t rounded = win_math_round_pc24(out->bits);
        if (rounded != out->bits) *flags |= 0x20u;
        out->bits = rounded;
    }
}
#endif

static double win_math_x86_reduce(uint64_t bits)
{
    const unsigned exponent = (unsigned)((bits >> 52u) & 0x7ffu);

    /* The i386 CRT uses FPREM1 with a scaled 2*pi before retrying x87
     * trigonometry for operands outside the instruction's range. The second
     * reduction uses the x87 approximation to pi with 64 fractional bits.
     * Keep both reductions exact until the call to host libm. */
    const uint64_t scaled_period = UINT64_C(0xc90fdaa22168c235);
    uint64_t low = (bits & UINT64_C(0x000fffffffffffff)) | UINT64_C(0x0010000000000000);
    for (unsigned shift = exponent - 1023u - 52u; shift != 0u; --shift) {
        const uint64_t complement = scaled_period - low;
        low = low >= complement ? low - complement : low + low;
    }
    int negative = (bits >> 63u) != 0u;
    if (low > scaled_period / 2u) {
        low = scaled_period - low;
        negative = !negative;
    }
    const uint64_t pi_fraction = UINT64_C(0x243f6a8885a308d3);
    unsigned high = 0u;
    int odd = 0;
    for (unsigned i = 0u; i < 64u; ++i) {
        high = (high << 1u) | (unsigned)(low >> 63u);
        low <<= 1u;
        odd = high > 3u || (high == 3u && low >= pi_fraction);
        if (odd) {
            high -= 3u + (low < pi_fraction);
            low -= pi_fraction;
        }
    }
    if (odd) {
        high = 3u - high - (pi_fraction < low);
        low = pi_fraction - low;
        negative = !negative;
    }
    const double reduced = (double)high + ldexp((double)low, -64);
    return negative ? -reduced : reduced;
}

static int win_math_x86_large_trig(const win_crt_math *math, uint64_t bits, win_math_output *out)
{
    const int single = math->kind == WIN_MATH_F1;
    double (*volatile operation)(double);
    char buffer[32];
    if (math->kind != WIN_MATH_D1 && !single) return 0;
    const uint64_t magnitude = bits & (win_math_sign_mask(single) - 1u);
    if (magnitude < (single ? UINT64_C(0x5f000000) : UINT64_C(0x43e0000000000000)) ||
        magnitude >= win_math_inf_bits(single)) return 0;
    const char *name = win_math_host_name(math, buffer);
    if (strcmp(name, "sin") == 0 || strcmp(name, "sinf") == 0) operation = sin;
    else if (strcmp(name, "cos") == 0 || strcmp(name, "cosf") == 0) operation = cos;
    else if (strcmp(name, "tan") == 0 || strcmp(name, "tanf") == 0) operation = tan;
    else return 0;
    if (single) bits = win_math_double_bits((double)win_math_float(bits));
    const double result = operation(win_math_x86_reduce(bits));
    out->bits = single ? win_math_float_bits((float)result) : win_math_double_bits(result);
    return 1;
}

static int win_math_bessel_zero_order(unsigned order, int first, int second, int negative_x, int downward)
{
    /* Once both recurrence terms are zero, only their signs participate.
     * The pair has four states, so large orders can skip entire cycles. */
    unsigned seen[4] = {0u};
    unsigned state = (unsigned)(first * 2 + second);
    if (!order) return first;
    for (unsigned i = 1u; i < order; ++i) {
        if (seen[state]) {
            order = i + (order - i) % (i - seen[state]);
            if (i == order) break;
        } else seen[state] = i;
        const int divided = (int)(state & 1u) ^ negative_x;
        const int subtracted = !(state & 2u);
        const int next = divided == subtracted ? divided : downward;
        state = ((state & 1u) << 1u) | (unsigned)next;
    }
    return (int)(state & 1u);
}

static int win_math_x86_large_bessel(const win_crt_math *math, const uint64_t args[3], unsigned mode, win_math_output *out)
{
    const char *name = math->name;
    const int first_kind = name[0] == '_' && name[1] == 'j';
    const int second_kind = name[0] == '_' && name[1] == 'y';
    if (!(first_kind || second_kind)) return 0;
    const int ordered = math->kind == WIN_MATH_ID;
    const uint64_t bits = args[ordered ? 1u : 0u];
    const uint64_t magnitude = bits & UINT64_C(0x7fffffffffffffff);
    const int32_t signed_order = ordered ? (int32_t)args[0] : name[2] == '1';
    const unsigned order = signed_order < 0 ? 0u - (unsigned)signed_order : (unsigned)signed_order;
    if (magnitude < UINT64_C(0x47f0000000000000) ||
        magnitude >= UINT64_C(0x7ff0000000000000) || (second_kind && (bits >> 63u))) return 0;

    /* The CRT's asymptotic amplitude is sqrt(2/(pi*x)). At these arguments
     * the two phase offsets round back to x before reducing it. When pi*x
     * overflows, the recurrence still determines the sign of the zero. */
    const double input = win_math_double(magnitude);
    const double denominator = input * 0x1.921fb54442d18p+1;
    double (*volatile phase_function)(double) = first_kind ? cos : sin;
    const double phase0 = input - 0x1.921fb54442d18p-1;
    const double phase1 = input - 0x1.2d97c7f3321d2p+1;
    const int negative_x = first_kind && (((bits >> 63u) != 0u) != (signed_order < 0));
    const double first = phase_function(win_math_x86_reduce(win_math_double_bits(phase0)));
    const int first_sign = first < 0.0;
    const int second_sign = (phase_function(win_math_x86_reduce(win_math_double_bits(phase1))) < 0.0) ^ negative_x;
    int negative = isinf(denominator) ? win_math_bessel_zero_order(order, first_sign, second_sign, negative_x, mode == 1u) :
        ((order & 1u) ? second_sign : first_sign) ^ ((order & 2u) != 0u);
    if (second_kind && signed_order < 0 && (order & 1u)) negative = !negative;
    out->bits = win_math_double_bits(sqrt(2.0 / denominator) * fabs(first)) |
        (negative ? UINT64_C(0x8000000000000000) : 0u);
    return 1;
}

/* The Windows recurrences use a loop up to the order, even after overflow.
 * Only shortcut cases with a known terminal result. Arguments around the
 * transition region need the recurrence, so refuse extreme orders there. */
static xxemul_status win_math_bound_bessel(const win_crt_math *math, uint64_t args[6], win_math_output *out, int *done)
{
    const int32_t n = (int32_t)args[0];
    const uint32_t order = n < 0 ? 0u - (uint32_t)n : (uint32_t)n;
    const uint64_t magnitude = args[1] & UINT64_C(0x7fffffffffffffff);
    if (order <= 16384u) return XXEMUL_STATUS_OK;
    if (magnitude >= UINT64_C(0x47f0000000000000) || !magnitude ||
        (math->name[1] == 'y' && (args[1] >> 63u))) {
        /* At sufficiently large x the multiplier in the recurrence is
         * too small to affect either seed. The two signs repeat every four
         * terms. Keep a nonzero order for the zero-input special case. */
        const int32_t reduced = 4 + (int32_t)(order & 3u);
        args[0] = (uint32_t)(n < 0 ? -reduced : reduced);
        return XXEMUL_STATUS_OK;
    }
    if (magnitude <= UINT64_C(0x4004000000000000)) {
        /* Both system CRTs eventually produce the indefinite NaN for the
         * measured nonzero small arguments, with errno left alone. */
        out->bits = UINT64_C(0xfff8000000000000);
        *done = 1;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static int win_math_compute(const win_crt_math *math, win_math_host host, const uint64_t arg[3], win_math_output *out)
{
    double integral;
    float integral_f;
    int integer = INT_MIN;
    /* UCRT nan/nanf return the default quiet NaN for every payload string. */
    const char *tag = "";
#define D(n) win_math_double(arg[n])
#define F(n) win_math_float(arg[n])
#define I(n) ((int32_t)arg[n])
#define DB(expr) out->bits = win_math_double_bits(expr)
#define FB(expr) out->bits = win_math_float_bits(expr)
    switch (math->kind) {
        case WIN_MATH_D1: if (!host.D1) return 0; DB(host.D1(D(0))); break;
        case WIN_MATH_D2: DB(host.D2(D(0), D(1))); break;
        case WIN_MATH_D3: DB(host.D3(D(0), D(1), D(2))); break;
        case WIN_MATH_DI: DB(host.DI(D(0), I(1))); break;
        case WIN_MATH_DIL: DB(host.DIL(D(0), (long)I(1))); break;
        case WIN_MATH_ID: if (!host.ID) return 0; DB(host.ID(I(0), D(1))); break;
        case WIN_MATH_F1: FB(host.F1(F(0))); break;
        case WIN_MATH_F2: FB(host.F2(F(0), F(1))); break;
        case WIN_MATH_F3: FB(host.F3(F(0), F(1), F(2))); break;
        case WIN_MATH_FI: FB(host.FI(F(0), I(1))); break;
        case WIN_MATH_FIL: FB(host.FIL(F(0), (long)I(1))); break;
        case WIN_MATH_DM:
            DB(host.DM(D(0), &integral));
            out->pointer_size = 8u;
            out->pointer_value = win_math_double_bits(integral);
            break;
        case WIN_MATH_FM:
            FB(host.FM(F(0), &integral_f));
            out->pointer_size = 4u;
            out->pointer_value = win_math_float_bits(integral_f);
            break;
        case WIN_MATH_DX: DB(host.DX(D(0), &integer)); break;
        case WIN_MATH_FX: FB(host.FX(F(0), &integer)); break;
        case WIN_MATH_DQ: DB(host.DQ(D(0), D(1), &integer)); out->pointer_index = 2u; break;
        case WIN_MATH_FQ: FB(host.FQ(F(0), F(1), &integer)); out->pointer_index = 2u; break;
        case WIN_MATH_DN: DB(host.DN(tag)); break;
        case WIN_MATH_FN: FB(host.FN(tag)); break;
        case WIN_MATH_DJ: out->bits = (uint32_t)host.DJ(D(0)); break;
        case WIN_MATH_FJ: out->bits = (uint32_t)host.FJ(F(0)); break;
        case WIN_MATH_CABS: {
            win_math_complex value = {D(0), D(1)};
            DB(host.CABS(value));
            break;
        }
        case WIN_MATH_DL: out->bits = win_math_long_result(host.DL(D(0))); break;
        case WIN_MATH_FL: out->bits = win_math_long_result(host.FL(F(0))); break;
        case WIN_MATH_DW: out->bits = (uint64_t)host.DW(D(0)); break;
        case WIN_MATH_FW: out->bits = (uint64_t)host.FW(F(0)); break;
        default: return 0;
    }
#undef D
#undef F
#undef I
#undef DB
#undef FB
    /* The quotient bits and the frexp exponent cannot equal INT_MIN. Some
     * CRT versions leave the output alone for a domain error. */
    if (integer != INT_MIN) {
        out->pointer_size = 4u;
        out->pointer_value = (uint32_t)integer;
    }
    return 1;
}

static void win_math_x86_compat(const win_api *api, const uint64_t args[3], uint16_t *flags,
                                win_math_output *out, int *math_errno, int x87_kernel)
{
    const win_crt_math *math = api->math;
    const char *name = math->name;
    const int legacy = win_math_msvcrt(api->module);
    const int fast_sse = math->abi == WIN_MATH_SSE && name[1] == '_';
    const uint64_t quiet_nan = UINT64_C(0x7ff8000000000000);
    const uint64_t negative_nan = UINT64_C(0xfff8000000000000);
    const uint64_t single_nan = UINT64_C(0x7fc00000);
    if (fast_sse) {
        /* The non-precise compiler entry points set FP status directly. */
        if (*math_errno == EDOM && (strcmp(name, "__libm_sse2_logf") == 0 || strcmp(name, "__libm_sse2_log10f") == 0) &&
            win_math_class(args[0], 1) != 2) out->bits = single_nan | 1u;
        *math_errno = 0;
        return;
    }

    if (legacy && !x87_kernel && strcmp(name, "_libm_sse2_sqrt_precise") == 0) *math_errno = 0;
    const uint64_t snan_mask = UINT64_C(0x7ff8000000000000);
    const int snan_left = (args[0] & snan_mask) == UINT64_C(0x7ff0000000000000) &&
        win_math_class(args[0], 0) == 2;
    const int snan_right = (args[1] & snan_mask) == UINT64_C(0x7ff0000000000000) &&
        win_math_class(args[1], 0) == 2;
    if (legacy && (strcmp(name, "fmod") == 0 || strcmp(name, "_CIfmod") == 0) &&
        win_math_class(args[0], 0) <= 0 && win_math_class(args[1], 0) == 1) {
        out->bits = negative_nan;
        *flags |= 1u;
        *math_errno = EDOM;
    }
    if (legacy && ((strcmp(name, "pow") == 0 && snan_left) ||
                   (strcmp(name, "_hypot") == 0 && (snan_left || snan_right)))) {
        out->bits = (snan_left ? args[0] : args[1]) | quiet_nan;
        *flags |= 1u;
        *math_errno = EDOM;
    }
    if (!legacy && snan_left && win_math_class(args[1], 0) == 0 && strcmp(name, "pow") == 0)
        out->bits = UINT64_C(0x3ff0000000000000);
    if (snan_left && strcmp(name, "fmod") == 0) {
        /* The i386 path divides the NaN payload across the x87 significand
         * words before reassembling a quiet double. */
        out->bits = (args[0] & UINT64_C(0xffffffffffe00000)) |
            ((uint32_t)args[0] >> 11u) | quiet_nan;
        *flags |= 1u;
        if (legacy) *math_errno = EDOM;
    }
    if (legacy && strcmp(name, "_nextafter") == 0 &&
        win_math_class(args[0], 0) == 0 && win_math_class(args[1], 0) == 0) out->bits = args[0];
    if (legacy && (strcmp(name, "atan2") == 0 || strcmp(name, "_CIatan2") == 0) &&
        win_math_class(args[0], 0) == 1 && win_math_class(args[1], 0) == 1) {
        out->bits = negative_nan;
        *flags |= 1u;
        *math_errno = EDOM;
    }
    if (*math_errno == EDOM) {
        if ((strcmp(name, "fmod") == 0 || strcmp(name, "_CIfmod") == 0) &&
            win_math_class(args[0], 0) != 2 && win_math_class(args[1], 0) != 2) out->bits = negative_nan;
        if (strcmp(name, "log2") == 0 || strcmp(name, "remainder") == 0) out->bits = quiet_nan;
        if (strcmp(name, "log2f") == 0 || strcmp(name, "remainderf") == 0) out->bits = single_nan;
    }
    if (legacy && math->kind == WIN_MATH_CABS &&
        (win_math_class(args[0], 0) == 2 || win_math_class(args[1], 0) == 2)) *math_errno = EDOM;
    if (math->abi == WIN_MATH_C && win_math_class(args[0], 0) == 2) {
        if (strcmp(name, "atan2") == 0 || (!snan_left && strcmp(name, "fmod") == 0) || strcmp(name, "cosh") == 0 ||
            strcmp(name, "sinh") == 0 || strcmp(name, "tanh") == 0 || (legacy && strcmp(name, "exp") == 0))
            out->bits = quiet_nan;
        if (legacy && (strcmp(name, "_hypot") == 0 || strcmp(name, "modf") == 0)) *math_errno = EDOM;
    }
    if ((strcmp(name, "hypot") == 0 || strcmp(name, "_hypot") == 0) &&
        win_math_class(args[0], 0) <= 0 && win_math_class(args[1], 0) <= 0 &&
        win_math_class(out->bits, 0) < 0) {
        /* i386 uses the ratio form, which rounds differently from the
         * compensated sum of squares in the x64 UCRT. */
        const uint64_t a = args[0] & UINT64_C(0x7fffffffffffffff);
        const uint64_t b = args[1] & UINT64_C(0x7fffffffffffffff);
        const double larger = win_math_double(a >= b ? a : b);
        const double ratio = win_math_double(a >= b ? b : a) / larger;
        const double hypot_value = larger * sqrt(1.0 + ratio * ratio);
        if (isfinite(hypot_value)) out->bits = win_math_double_bits(hypot_value);
    }
}

#if defined(_WIN32)
typedef int *(__cdecl *win_crt_errno_function)(void);
typedef struct win_crt_host_module {
    HMODULE handle;
    win_crt_errno_function get_errno;
    _locale_t locale;
    FARPROC format, format_count, scan;
    FARPROC thread_locale, numeric_locale, locale_details, invalid_handler;
    FARPROC entries[sizeof(win_crt_math_table) / sizeof(*win_crt_math_table)];
} win_crt_host_module;

enum { WIN_CRT_HOST_UCRT, WIN_CRT_HOST_MSVCRT, WIN_CRT_HOST_NTDLL, WIN_CRT_HOST_COUNT };
static win_crt_host_module win_crt_host_modules[WIN_CRT_HOST_COUNT];
static INIT_ONCE win_crt_host_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK win_crt_host_initialize(PINIT_ONCE once, PVOID parameter, PVOID *context)
{
    static const wchar_t *const names[] = {L"ucrtbase.dll", L"msvcrt.dll", L"ntdll.dll"};
    const DWORD last_error = GetLastError();
    const int saved_errno = errno;
    (void)once;
    (void)parameter;
    (void)context;
    for (unsigned i = 0u; i < WIN_CRT_HOST_COUNT; ++i) {
        win_crt_host_module *module = &win_crt_host_modules[i];
        FARPROC entry;
        /* Hold a reference for as long as cached pointers can be called. */
        module->handle = LoadLibraryExW(names[i], NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module->handle) continue;
        entry = GetProcAddress(module->handle, "_errno");
        memcpy(&module->get_errno, &entry, sizeof(entry));
        if (i != WIN_CRT_HOST_NTDLL) {
            _locale_t (__cdecl *create)(int, const char *);
            entry = GetProcAddress(module->handle, "_create_locale");
            if (entry) {
                memcpy(&create, &entry, sizeof(entry));
                module->locale = create(LC_ALL, "C");
            }
            module->thread_locale = GetProcAddress(module->handle, "_configthreadlocale");
            module->numeric_locale = GetProcAddress(module->handle, "setlocale");
            module->locale_details = GetProcAddress(module->handle, "localeconv");
            module->invalid_handler = GetProcAddress(module->handle, "_set_thread_local_invalid_parameter_handler");
            if (i == WIN_CRT_HOST_UCRT) {
                module->format = module->format_count = GetProcAddress(module->handle, "__stdio_common_vsprintf");
                module->scan = GetProcAddress(module->handle, "__stdio_common_vsscanf");
            } else {
                module->format = GetProcAddress(module->handle, "_vsnprintf_l");
                module->format_count = GetProcAddress(module->handle, "_vscprintf_l");
                module->scan = GetProcAddress(module->handle, "_sscanf_l");
            }
        }
        for (size_t j = 0u; j < sizeof(module->entries) / sizeof(*module->entries); ++j) {
            const win_crt_math *math = &win_crt_math_table[j];
            char buffer[32];
            const char *name = math->name;
            if (math->kind == WIN_MATH_TEXT && !(math->host.text & (WIN_TEXT_FORMAT | WIN_TEXT_LOCALE))) {
                const int length = snprintf(buffer, sizeof(buffer), "%s%s_l", name[0] == '_' ? "" : "_", name);
                if (length < 0 || (size_t)length >= sizeof(buffer)) continue;
                name = buffer;
            } else if (math->kind < WIN_MATH_TEXT || (math->kind > WIN_MATH_TEXT && math->kind < WIN_MATH_ISNAN)) {
                name = win_math_host_name(math, buffer);
            }
            module->entries[j] = GetProcAddress(module->handle, name);
        }
    }
    errno = saved_errno;
    SetLastError(last_error);
    return TRUE;
}

static const win_crt_host_module *win_crt_host_get(unsigned index)
{
    (void)InitOnceExecuteOnce(&win_crt_host_once, win_crt_host_initialize, NULL, NULL);
    return &win_crt_host_modules[index];
}

/* Windows ships distinct UCRT and system CRT implementations. For example,
 * their Bessel functions differ in both accuracy and errno. Use the actual
 * host export when it accepts ordinary C arguments. Older DLLs and hosts
 * without the export use the typed libm bindings from the table. */
static win_math_host win_math_windows_host(const win_api *api, int bessel_legacy, int **legacy_errno)
{
    const win_crt_math *math = api->math;
    win_math_host host = math->host;
    const int legacy = bessel_legacy || win_math_msvcrt(api->module);
    const win_crt_host_module *module = win_crt_host_get(legacy ? WIN_CRT_HOST_MSVCRT :
        win_equal(api->module, "ntdll.dll") ? WIN_CRT_HOST_NTDLL : WIN_CRT_HOST_UCRT);
    const FARPROC entry = module->entries[math - win_crt_math_table];
    if (entry && (!legacy || module->get_errno)) {
        if (legacy) *legacy_errno = module->get_errno();
        /* The table determines the function type at the call site. */
        memcpy(&host, &entry, sizeof(entry));
    }
    return host;
}
#endif

#include "xxemul_windows_crt_text.inc"
#include "xxemul_windows_crt_fenv.inc"
#include "xxemul_windows_crt_printf.inc"

static xxemul_status win_crt_math_call(xxemul_windows *process, const win_api *api, uint64_t *result)
{
#if !WIN_MATH_NATIVE_MXCSR
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
#endif
    static const unsigned arm_rounding[] = {0u, 2u, 1u, 3u};
    const win_crt_math *math = api->math;
    const win_math_signature *signature;
    win_math_signature text_signature;
    xxemul *e = process->emulator;
    uint64_t args[6] = {0}, hidden = 0u;
    win_math_output out = {0u, 0u, 1u, 0u};
    uint32_t masks, control;
    uint16_t flags = 0u, sse_flags = 0u;
    unsigned mode;
    int flush_input, flush_output, math_errno = 0;
    win_math_host host = math->host;
    int *legacy_errno = NULL, saved_legacy_errno = 0;
#if !WIN_MATH_NATIVE_MXCSR
    fenv_t environment;
#endif
    xxemul_status status;
    const int arm = e->arch == XXEMUL_ARCH_ARM, word = win_word_size(e);
    const int x87 = !arm && word == 4 && math->abi != WIN_MATH_SSE;
    const int precise_sqrt = !arm && word == 4 && math->abi == WIN_MATH_SSE &&
        strcmp(math->name, "_libm_sse2_sqrt_precise") == 0;
    /* With directed SSE rounding the precise helper computes in x87 and
     * still returns through XMM0. */
    const int x87_kernel = x87 || (precise_sqrt && (e->x86_mxcsr & 0x6000u));
    const int saved_errno = errno;
    const int native_flush = WIN_MATH_NATIVE_MXCSR && !arm && word == 8;
    const int bitwise = !native_flush && (win_prefix(math->name, "fabs") || win_prefix(math->name, "_chgsign") ||
                        win_prefix(math->name, "copysign") || win_prefix(math->name, "_copysign"));
#if WIN_MATH_HOST_SSE2
    const uint32_t host_mxcsr = _mm_getcsr();
#endif

    if (math->kind == WIN_MATH_REFUSE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (math->kind == WIN_MATH_ENV) return win_crt_environment_call(process, api, result);
    if (math->kind == WIN_MATH_FTOL) {
#if XXEMUL_ENABLE_X86
        if (e->x87_status & (uint16_t)~e->x87_control & 0x3fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (win_prefix(math->name, "_ftol2_sse")) {
            /* With SSE2 these are CVTTSD2SI: 32 bits in EAX, EDX stays. */
            const xxemul_status converted = xxemul_x87_pop_truncated(e, result);
            if (converted != XXEMUL_STATUS_OK) return converted;
            if (*result + UINT64_C(0x80000000) > UINT32_MAX) *result = UINT32_C(0x80000000);
            *result &= UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        /* The older helpers return EDX:EAX. */
        return win_crt_ftol(e, result);
#else
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
    }
#if !defined(_WIN32) && !defined(__unix__) && !defined(__APPLE__)
    if (math->name[0] == '_' && (math->name[1] == 'j' || math->name[1] == 'y'))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
    if (math->kind == WIN_MATH_TEXT) {
        text_signature = win_math_text_signature(math->host.text);
        signature = &text_signature;
    } else signature = &win_math_signatures[math->kind];
    if (math->kind >= WIN_MATH_ISNAN) return win_math_integer(process, api, signature, result);
    if (arm) {
        control = word == 4 ? e->arm.fpsr : e->arm.fpcr;
        masks = ~(control >> 8u);
        mode = arm_rounding[(control >> 22u) & 3u];
        flush_input = flush_output = (control & 0x01000000u) != 0u;
        if (e->arm.fpsr & ~masks & 0x9fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (x87_kernel) {
        control = e->x87_control;
        masks = control;
        mode = (control >> 10u) & 3u;
        flush_input = flush_output = 0;
        if (e->x87_status & ~masks & 0x3fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (math->abi == WIN_MATH_C && win_math_is_fp(signature->result)) {
            const unsigned slot = (e->x87_top + 7u) & 7u;
            if (((e->x87_tags >> (slot * 2u)) & 3u) != 3u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    } else {
        control = e->x86_mxcsr;
        masks = control >> 7u;
        mode = (control >> 13u) & 3u;
        flush_input = (control & 0x40u) != 0u;
        flush_output = (control & 0x8000u) != 0u;
        if (e->x86_mxcsr & ~masks & 0x3fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (bitwise || native_flush) flush_input = flush_output = 0;
    unsigned host_mode = mode;
    const int x87_sqrt = x87_kernel && (precise_sqrt || strcmp(math->name, "sqrt") == 0 ||
                                       strcmp(math->name, "_CIsqrt") == 0);
    if (x87_sqrt || (mode && !arm && word == 4 && win_math_i386_nearest(math, win_math_msvcrt(api->module))))
        host_mode = 0u;

    /* The x87 argument conversion can itself use host arithmetic. Include
     * it in the saved environment, and publish effects only to the guest. */
    status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#if WIN_MATH_NATIVE_MXCSR
    {
        _mm_setcsr(0x1f80u | (host_mode << 13u) | (native_flush ? control & 0x8040u : 0u));
        {
#else
    if (feholdexcept(&environment) == 0) {
#if WIN_MATH_HOST_SSE2
        /* Libm starts with full IEEE operands. Guest flush modes are
         * applied to its inputs and result, independently of host MXCSR. */
        _mm_setcsr(_mm_getcsr() & ~UINT32_C(0x8040));
#endif
        if (fesetround(rounding[host_mode]) == 0) {
#endif
            errno = 0;
            status = win_math_read(process, math, signature, args, &hidden);
            if (status == XXEMUL_STATUS_OK) {
                if (!bitwise && !native_flush) {
                    for (unsigned i = 0u; i < sizeof(signature->args) / sizeof(*signature->args); ++i) {
                        const win_math_type type = signature->args[i];
                        const int single = type == WIN_MATH_F32;
                        if (win_math_is_fp(type) && win_math_class(args[i], single) == -2) {
                            if (flush_input) args[i] &= win_math_sign_mask(single);
                            if (arm ? flush_input : !flush_input) flags |= 2u;
                        }
                    }
                }
                if (math->kind == WIN_MATH_TEXT) {
                    status = win_math_text_compute(process, api, args, &out.bits);
                    flags |= win_math_host_flags();
                    if (x87 && !(math->host.text & (WIN_TEXT_FORMAT | WIN_TEXT_STORE)) &&
                        win_math_class(out.bits, signature->result == WIN_MATH_F32) == -2)
                        flags |= 2u;  /* Loading the parser's binary result into ST(0). */
                } else {
                    int bessel_done = 0;
                    if (math->kind == WIN_MATH_ID)
                        status = win_math_bound_bessel(math, args, &out, &bessel_done);
#if defined(_WIN32)
                    if (status == XXEMUL_STATUS_OK && !bessel_done) {
                        /* The i386 UCRT kept the legacy Bessel approximations
                         * for finite inputs. Preserve UCRT domain handling. */
                        const int j = math->name[0] == '_' && math->name[1] == 'j';
                        const int y = math->name[0] == '_' && math->name[1] == 'y';
                        const uint64_t bessel = args[math->kind == WIN_MATH_ID ? 1u : 0u];
                        const int old_approx = x87 && (j || y) && win_math_class(bessel, 0) < 0 &&
                                               (j || !(bessel >> 63u));
                        host = win_math_windows_host(api, old_approx, &legacy_errno);
                        if (legacy_errno) {
                            saved_legacy_errno = *legacy_errno;
                            *legacy_errno = 0;
                        }
                    }
#endif
                    if (status != XXEMUL_STATUS_OK || bessel_done) {
                        /* The bounded Bessel path handled the call. */
                    } else if (!arm && word == 4 && strcmp(math->name, "powf") == 0) {
                        /* The i386 entry point converts a double power result.
                         * Overflow in the conversion sets status without errno. */
                        double (*volatile power)(double, double) = pow;
                        out.bits = win_math_float_bits((float)power((double)win_math_float(args[0]), (double)win_math_float(args[1])));
#if XXEMUL_ENABLE_X86
                    } else if (x87_sqrt && args[0] && args[0] < UINT64_C(0x7ff0000000000000) &&
                               ((control >> 8u) & 3u) != 2u) {
                        out.bits = xxemul_x87_sqrt_double(args[0], (uint16_t)control, &flags);
#endif
                    } else {
                        const int x86_compat = !arm && word == 4 &&
                            (win_math_x86_large_trig(math, args[0], &out) || win_math_x86_large_bessel(math, args, mode, &out));
                        if (!x86_compat && !win_math_compute(math, host, args, &out)) status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    }
                    math_errno = legacy_errno ? *legacy_errno : errno;
                    flags |= win_math_host_flags();
                    if (!arm && word == 4) {
                        win_math_x86_compat(api, args, &flags, &out, &math_errno, x87_kernel);
#if XXEMUL_ENABLE_X86
                        if (x87 && !mode && !(control & 0x300u) && signature->result == WIN_MATH_F64 &&
                            status == XXEMUL_STATUS_OK)
                            win_math_i386_pc24(api, args, (uint16_t)control, &flags, &out);
#endif
                        flags |= win_math_host_flags();
                        if (precise_sqrt && !x87_kernel && (args[0] >> 63u) && win_math_class(args[0], 0) != 2)
                            flags &= 0x3eu;
                    }
                }
                if (win_math_is_fp(signature->result)) {
                    const int single = signature->result == WIN_MATH_F32;
                    const int classification = win_math_class(out.bits, single);
                    if (flush_output && classification == -2) {
                        out.bits &= win_math_sign_mask(single);
                        flags |= 0x30u;
                    }
                    if (arm && !bitwise && (control & 0x02000000u) && classification == 2)
                        out.bits = single ? UINT64_C(0x7fc00000) : UINT64_C(0x7ff8000000000000);
                    if (x87 && single) out.bits = win_math_double_bits((double)win_math_float(out.bits));
                }
            }
        }
#if !WIN_MATH_NATIVE_MXCSR
        (void)fesetenv(&environment);
#endif
    }
#if WIN_MATH_HOST_SSE2
    _mm_setcsr(host_mxcsr);
#endif
    if (legacy_errno) *legacy_errno = saved_legacy_errno;
    errno = saved_errno;
    if (status != XXEMUL_STATUS_OK) return status;
    if (x87 && win_math_ucrt(api->module) &&
        (win_prefix(math->name, "rint") || win_prefix(math->name, "nearbyint") ||
         win_prefix(math->name, "lrint") || win_prefix(math->name, "llrint"))) {
        /* These use SSE rounding even with the i386 x87 return convention.
         * The integer variants also signal invalid on the x87 unit. */
        sse_flags = flags & 0x3du;
        flags = math->kind == WIN_MATH_D1 || math->kind == WIN_MATH_F1 ? 0u : flags & 1u;
    }
    if (arm) {
        flags = win_math_arm_flags(flags);
        e->arm.fpsr |= flags;
    } else if (x87_kernel) {
        win_crt_raise_x87(e, flags);
        e->x86_mxcsr |= sse_flags;
    }
    else e->x86_mxcsr |= flags;
    if ((flags & ~masks) || (sse_flags & ~(e->x86_mxcsr >> 7u))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;

    if (out.pointer_size && !win_store(process, args[out.pointer_index], out.pointer_size, out.pointer_value))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (math_errno == EDOM || math_errno == ERANGE) {
        status = win_crt_errno(process, math_errno == EDOM ? 33u : 34u);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return win_math_write(process, api, signature, out.bits, 0u, hidden, result);
}

