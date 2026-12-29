/* SPDX-License-Identifier: MIT */

typedef enum win_math_abi {
    WIN_MATH_C, WIN_MATH_X87, WIN_MATH_SSE
} win_math_abi;

typedef enum win_math_kind {
    WIN_MATH_D1, WIN_MATH_D2, WIN_MATH_D3, WIN_MATH_DI, WIN_MATH_DIL, WIN_MATH_ID,
    WIN_MATH_F1, WIN_MATH_F2, WIN_MATH_F3, WIN_MATH_FI, WIN_MATH_FIL,
    WIN_MATH_DM, WIN_MATH_FM, WIN_MATH_DX, WIN_MATH_FX, WIN_MATH_DQ, WIN_MATH_FQ,
    WIN_MATH_DN, WIN_MATH_FN, WIN_MATH_DJ, WIN_MATH_FJ, WIN_MATH_CABS, WIN_MATH_TEXT,
    WIN_MATH_DL, WIN_MATH_FL, WIN_MATH_DW, WIN_MATH_FW, WIN_MATH_ENV,
    WIN_MATH_ISNAN, WIN_MATH_ISNANF, WIN_MATH_FINITE, WIN_MATH_FINITEF,
    WIN_MATH_FPCLASS, WIN_MATH_FPCLASSF, WIN_MATH_CLASS, WIN_MATH_CLASSF,
    WIN_MATH_SIGN, WIN_MATH_SIGNF, WIN_MATH_TEST, WIN_MATH_TESTF,
    WIN_MATH_ABS, WIN_MATH_ABSW, WIN_MATH_DIV, WIN_MATH_DIVW, WIN_MATH_FTOL, WIN_MATH_REFUSE
} win_math_kind;

/* Use typed calls for host libm and keep the Windows long double ABI even
 * when host long double is wider. Windows long arguments are 32-bit. */
typedef struct win_math_complex {
    double real, imaginary;
} win_math_complex;

enum {
    WIN_TEXT_WIDE = 1u, WIN_TEXT_LOCALE = 2u, WIN_TEXT_END = 4u,
    WIN_TEXT_FLOAT = 8u, WIN_TEXT_STORE = 16u, WIN_TEXT_EXTENDED = 32u,
    WIN_TEXT_FORMAT = 64u, WIN_TEXT_FIXED = 128u, WIN_TEXT_GENERAL = 256u,
    WIN_TEXT_SECURE = 512u, WIN_TEXT_MODERN = 1024u
};

typedef enum win_crt_fp_operation {
    WIN_FP_CONTROL, WIN_FP_CONTROL87, WIN_FP_CONTROL2, WIN_FP_CONTROL_S,
    WIN_FP_CLEAR, WIN_FP_STATUS, WIN_FP_STATUS2, WIN_FP_RESET,
    WIN_FP_GETROUND, WIN_FP_SETROUND, WIN_FP_GETENV, WIN_FP_SETENV,
    WIN_FP_HOLD, WIN_FP_TEST, WIN_FP_CLEAR_EXCEPT, WIN_FP_GETFLAGS, WIN_FP_SETFLAGS, WIN_FP_DIFF32, WIN_FP_DIFF64
} win_crt_fp_operation;

typedef union win_math_host {
    double (*D1)(double), (*D2)(double, double), (*D3)(double, double, double);
    double (*DI)(double, int), (*ID)(int, double);
    double (*DIL)(double, long);
    float (*F1)(float), (*F2)(float, float), (*F3)(float, float, float), (*FI)(float, int);
    float (*FIL)(float, long);
    double (*DM)(double, double *), (*DX)(double, int *), (*DQ)(double, double, int *);
    float (*FM)(float, float *), (*FX)(float, int *), (*FQ)(float, float, int *);
    double (*DN)(const char *);
    float (*FN)(const char *);
    int (*DJ)(double), (*FJ)(float);
    long (*DL)(double), (*FL)(float);
    long long (*DW)(double), (*FW)(float);
    double (*CABS)(win_math_complex);
    unsigned text;
} win_math_host;

struct win_crt_math {
    const char *name;
    win_math_host host;
    uint32_t exports;
    uint8_t isolated_exports;
    win_math_kind kind;
    win_math_abi abi;
};

static double win_math_chgsign(double value) { return -value; }
static float win_math_chgsignf(float value) { return -value; }

#if defined(_WIN32) && defined(_MSC_VER)
#define WIN_MATH_SCALB _scalb
#else
#define WIN_MATH_SCALB scalbln
#endif

#if defined(_WIN32) && defined(_MSC_VER)
#define WIN_MATH_J0 _j0
#define WIN_MATH_J1 _j1
#define WIN_MATH_JN _jn
#define WIN_MATH_Y0 _y0
#define WIN_MATH_Y1 _y1
#define WIN_MATH_YN _yn
#define WIN_MATH_BESSEL(entry, name, kind, host) entry(name, kind, host, C, EXPORT_SET_9, 3u)
#elif defined(__unix__) || defined(__APPLE__)
#define WIN_MATH_J0 j0
#define WIN_MATH_J1 j1
#define WIN_MATH_JN jn
#define WIN_MATH_Y0 y0
#define WIN_MATH_Y1 y1
#define WIN_MATH_YN yn
#define WIN_MATH_BESSEL(entry, name, kind, host) entry(name, kind, host, C, EXPORT_SET_9, 3u)
#else
/* Strict C11 MinGW hides the Bessel declarations. Retain the guest export
 * slots and refuse calls on hosts without a declared implementation. */
#define WIN_MATH_BESSEL(entry, name, kind, host) entry(name, REFUSE, NULL, C, EXPORT_SET_9, 3u)
#endif

#define MATH_HOST_CABS(fn, data) {.CABS = fn}
#define MATH_HOST_TEXT(fn, data) {.text = data}
#define MATH_HOST_ENV(fn, data) {.text = data}
#define MATH_HOST_D1(fn, data) {.D1 = fn}
#define MATH_HOST_D2(fn, data) {.D2 = fn}
#define MATH_HOST_D3(fn, data) {.D3 = fn}
#define MATH_HOST_DI(fn, data) {.DI = fn}
#define MATH_HOST_DIL(fn, data) {.DIL = fn}
#define MATH_HOST_ID(fn, data) {.ID = fn}
#define MATH_HOST_F1(fn, data) {.F1 = fn}
#define MATH_HOST_F2(fn, data) {.F2 = fn}
#define MATH_HOST_F3(fn, data) {.F3 = fn}
#define MATH_HOST_FI(fn, data) {.FI = fn}
#define MATH_HOST_FIL(fn, data) {.FIL = fn}
#define MATH_HOST_DM(fn, data) {.DM = fn}
#define MATH_HOST_FM(fn, data) {.FM = fn}
#define MATH_HOST_DX(fn, data) {.DX = fn}
#define MATH_HOST_FX(fn, data) {.FX = fn}
#define MATH_HOST_DQ(fn, data) {.DQ = fn}
#define MATH_HOST_FQ(fn, data) {.FQ = fn}
#define MATH_HOST_DN(fn, data) {.DN = fn}
#define MATH_HOST_FN(fn, data) {.FN = fn}
#define MATH_HOST_DJ(fn, data) {.DJ = fn}
#define MATH_HOST_FJ(fn, data) {.FJ = fn}
#define MATH_HOST_DL(fn, data) {.DL = fn}
#define MATH_HOST_FL(fn, data) {.FL = fn}
#define MATH_HOST_DW(fn, data) {.DW = fn}
#define MATH_HOST_FW(fn, data) {.FW = fn}
#define MATH_HOST_ISNAN(fn, data) {0}
#define MATH_HOST_ISNANF(fn, data) {0}
#define MATH_HOST_FINITE(fn, data) {0}
#define MATH_HOST_FINITEF(fn, data) {0}
#define MATH_HOST_FPCLASS(fn, data) {0}
#define MATH_HOST_FPCLASSF(fn, data) {0}
#define MATH_HOST_CLASS(fn, data) {0}
#define MATH_HOST_CLASSF(fn, data) {0}
#define MATH_HOST_SIGN(fn, data) {0}
#define MATH_HOST_SIGNF(fn, data) {0}
#define MATH_HOST_TEST(fn, data) {0}
#define MATH_HOST_TESTF(fn, data) {0}
#define MATH_HOST_ABS(fn, data) {0}
#define MATH_HOST_ABSW(fn, data) {0}
#define MATH_HOST_DIV(fn, data) {0}
#define MATH_HOST_DIVW(fn, data) {0}
#define MATH_HOST_FTOL(fn, data) {0}
#define MATH_HOST_REFUSE(fn, data) {0}
#define MATH_ENTRY(name, kind, fn, abi, mask, isolated) \
    {#name, MATH_HOST_##kind(win_math_host_##name, fn), mask, isolated, WIN_MATH_##kind, WIN_MATH_##abi},

/* Windows DLL export directories for i386/AMD64 and the Windows SDK import
 * libraries for ARM/ARM64. UCRT API-set handles alias ucrtbase in the loader.
 * The ARM system msvcrt surface uses the legacy exports shared with VC110. */
#define UCRT_X86 (UINT32_C(1) << 0u)
#define UCRT_X64 (UINT32_C(1) << 1u)
#define UCRT_ARM (UINT32_C(1) << 2u)
#define UCRT_ARM64 (UINT32_C(1) << 3u)
#define MSVCRT_X86 (UINT32_C(1) << 4u)
#define MSVCRT_X64 (UINT32_C(1) << 5u)
#define MSVCRT_ARM (UINT32_C(1) << 6u)
#define MSVCRT_ARM64 (UINT32_C(1) << 7u)
#define NTDLL_X86 (UINT32_C(1) << 8u)
#define NTDLL_X64 (UINT32_C(1) << 9u)
#define NTDLL_ARM (UINT32_C(1) << 10u)
#define NTDLL_ARM64 (UINT32_C(1) << 11u)
#define CRTDLL_X86 (UINT32_C(1) << 12u)
#define VC70_X86 (UINT32_C(1) << 13u)
#define VC71_X86 (UINT32_C(1) << 14u)
#define VC80_X86 (UINT32_C(1) << 15u)
#define VC80_X64 (UINT32_C(1) << 16u)
#define VC90_X86 (UINT32_C(1) << 17u)
#define VC90_X64 (UINT32_C(1) << 18u)
#define VC100_X86 (UINT32_C(1) << 19u)
#define VC100_X64 (UINT32_C(1) << 20u)
#define VC110_X86 (UINT32_C(1) << 21u)
#define VC110_X64 (UINT32_C(1) << 22u)
#define VC110_ARM (UINT32_C(1) << 23u)
#define VC120_X86 (UINT32_C(1) << 24u)
#define VC120_X64 (UINT32_C(1) << 25u)
#define VC120_ARM (UINT32_C(1) << 26u)

#define EXPORT_SET_0 (UCRT_X86 | MSVCRT_X86 | CRTDLL_X86 | VC70_X86 | VC71_X86 | VC80_X86 | VC90_X86 | VC100_X86 | VC110_X86 | VC120_X86)
#define EXPORT_SET_1 (UCRT_X86 | MSVCRT_X86 | NTDLL_X86 | CRTDLL_X86 | VC70_X86 | VC71_X86 | VC80_X86 | VC90_X86 | VC100_X86 | VC110_X86 | VC120_X86)
#define EXPORT_SET_2 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_3 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64)
#define EXPORT_SET_4 (UCRT_ARM | VC110_ARM | VC120_ARM)
#define EXPORT_SET_5 (UCRT_X86 | MSVCRT_X86 | VC80_X86 | VC90_X86 | VC100_X86 | VC110_X86 | VC120_X86)
#define EXPORT_SET_6 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X86 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | VC80_X86 | VC80_X64 | VC90_X86 | VC90_X64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_7 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X86 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | VC70_X86 | VC71_X86 | VC80_X86 | VC80_X64 | VC90_X86 | VC90_X64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_8 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | VC80_X86 | VC80_X64 | VC90_X86 | VC90_X64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_9 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X86 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | CRTDLL_X86 | VC70_X86 | VC71_X86 | VC80_X86 | VC80_X64 | VC90_X86 | VC90_X64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_10 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X64 | VC80_X64 | VC90_X64 | VC100_X64 | VC110_X64 | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_11 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | VC120_X86)
#define EXPORT_SET_12 (UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X64 | VC80_X64 | VC90_X64 | VC100_X64 | VC110_X64 | VC120_X64)
#define EXPORT_SET_13 (UCRT_X64 | UCRT_ARM64 | MSVCRT_X64 | VC80_X64 | VC90_X64 | VC100_X64 | VC110_X64 | VC120_X64)
#define EXPORT_SET_14 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | VC80_X86 | VC80_X64 | VC90_X86 | VC90_X64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_15 (UCRT_X86 | MSVCRT_X86 | VC110_X86 | VC120_X86)
#define EXPORT_SET_16 (UCRT_X86 | MSVCRT_X86 | NTDLL_X86 | VC110_X86 | VC120_X86)
#define EXPORT_SET_17 (UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | VC80_X64 | VC90_X64 | VC100_X64 | VC110_X64 | VC110_ARM | VC120_X64 | VC120_ARM)
#define EXPORT_SET_18 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X86 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | NTDLL_X86 | NTDLL_X64 | NTDLL_ARM | NTDLL_ARM64 | CRTDLL_X86 | VC70_X86 | VC71_X86 | VC80_X86 | VC80_X64 | VC90_X86 | VC90_X64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_19 (UCRT_ARM | UCRT_ARM64 | VC110_ARM | VC120_ARM)
#define EXPORT_SET_20 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | VC100_X86 | VC100_X64 | VC110_X86 | VC110_X64 | VC110_ARM | VC120_X86 | VC120_X64 | VC120_ARM)
#define EXPORT_SET_21 (UCRT_X86 | UCRT_X64 | UCRT_ARM | UCRT_ARM64 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64 | VC80_X64 | VC90_X64 | VC100_X64 | VC110_X64 | VC110_ARM | VC120_X64 | VC120_ARM)
#define EXPORT_SET_22 (MSVCRT_X86 | NTDLL_X86)
#define EXPORT_SET_23 (MSVCRT_X86)

#define WIN_MATH_ENTRIES(MATH_ENTRY) \
    MATH_ENTRY(_CIacos, D1, acos, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIasin, D1, asin, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIatan, D1, atan, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIatan2, D2, atan2, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIcos, D1, cos, X87, EXPORT_SET_1, 1u) \
    MATH_ENTRY(_CIcosh, D1, cosh, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIexp, D1, exp, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIfmod, D2, fmod, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIlog, D1, log, X87, EXPORT_SET_1, 1u) \
    MATH_ENTRY(_CIlog10, D1, log10, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIpow, D2, pow, X87, EXPORT_SET_1, 1u) \
    MATH_ENTRY(_CIsin, D1, sin, X87, EXPORT_SET_1, 1u) \
    MATH_ENTRY(_CIsinh, D1, sinh, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CIsqrt, D1, sqrt, X87, EXPORT_SET_1, 1u) \
    MATH_ENTRY(_CItan, D1, tan, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_CItanh, D1, tanh, X87, EXPORT_SET_0, 1u) \
    MATH_ENTRY(_Cbuild, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(_Cmulcc, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_Cmulcr, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_FCbuild, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(_FCmulcc, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_FCmulcr, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_FPE_Raise, REFUSE, none, C, EXPORT_SET_4, 0u) \
    MATH_ENTRY(_LCbuild, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(_LCmulcc, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_LCmulcr, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(__control87_2, ENV, WIN_FP_CONTROL2, C, UCRT_X86, 1u) \
    MATH_ENTRY(__libm_sse2_acos, D1, acos, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_acosf, F1, acosf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_asin, D1, asin, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_asinf, F1, asinf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_atan, D1, atan, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_atan2, D2, atan2, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_atanf, F1, atanf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_cos, D1, cos, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_cosf, F1, cosf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_exp, D1, exp, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_expf, F1, expf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_log, D1, log, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_log10, D1, log10, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_log10f, F1, log10f, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_logf, F1, logf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_pow, D2, pow, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_powf, F2, powf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_sin, D1, sin, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_sinf, F1, sinf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_tan, D1, tan, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(__libm_sse2_tanf, F1, tanf, SSE, EXPORT_SET_5, 1u) \
    MATH_ENTRY(_abs64, ABSW, none, C, EXPORT_SET_6, 0u) \
    MATH_ENTRY(_atodbl, TEXT, WIN_TEXT_STORE, C, EXPORT_SET_7, 3u) \
    MATH_ENTRY(_atodbl_l, TEXT, WIN_TEXT_STORE | WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_atof_l, TEXT, WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_atoflt, TEXT, WIN_TEXT_STORE | WIN_TEXT_FLOAT, C, EXPORT_SET_8, 3u) \
    MATH_ENTRY(_atoflt_l, TEXT, WIN_TEXT_STORE | WIN_TEXT_FLOAT | WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_atoldbl, TEXT, WIN_TEXT_STORE | WIN_TEXT_EXTENDED, C, EXPORT_SET_7, 3u) \
    MATH_ENTRY(_atoldbl_l, TEXT, WIN_TEXT_STORE | WIN_TEXT_EXTENDED | WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_cabs, CABS, none, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_chgsign, D1, win_math_chgsign, C, EXPORT_SET_9, 0u) \
    MATH_ENTRY(_chgsignf, F1, win_math_chgsignf, C, EXPORT_SET_10, 0u) \
    MATH_ENTRY(_clearfp, ENV, WIN_FP_CLEAR, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_control87, ENV, WIN_FP_CONTROL87, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_controlfp, ENV, WIN_FP_CONTROL, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_controlfp_s, ENV, WIN_FP_CONTROL_S, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_copysign, D2, copysign, C, EXPORT_SET_9, 0u) \
    MATH_ENTRY(_copysignf, F2, copysignf, C, EXPORT_SET_10, 0u) \
    MATH_ENTRY(_d_int, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_dclass, CLASS, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_dexp, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_difftime32, ENV, WIN_FP_DIFF32, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_difftime64, ENV, WIN_FP_DIFF64, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_dlog, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_dnorm, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_dpcomp, REFUSE, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_dpoly, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_dscale, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_dsign, SIGN, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_dsin, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_dtest, TEST, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_dunscale, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ecvt, TEXT, WIN_TEXT_FORMAT, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_ecvt_s, TEXT, WIN_TEXT_FORMAT | WIN_TEXT_SECURE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_except1, REFUSE, none, C, EXPORT_SET_11, 3u) \
    MATH_ENTRY(_fcvt, TEXT, WIN_TEXT_FORMAT | WIN_TEXT_FIXED, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_fcvt_s, TEXT, WIN_TEXT_FORMAT | WIN_TEXT_FIXED | WIN_TEXT_SECURE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_fd_int, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_fdclass, CLASSF, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_fdexp, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_fdlog, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_fdnorm, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_fdpcomp, REFUSE, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_fdpoly, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_fdscale, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_fdsign, SIGNF, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_fdsin, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_fdtest, TESTF, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(_fdunscale, REFUSE, none, C, EXPORT_SET_3, 0u) \
    MATH_ENTRY(_finite, FINITE, none, C, EXPORT_SET_9, 0u) \
    MATH_ENTRY(_finitef, FINITEF, none, C, EXPORT_SET_12, 0u) \
    MATH_ENTRY(_fpclass, FPCLASS, none, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_fpclassf, FPCLASSF, none, C, EXPORT_SET_13, 2u) \
    MATH_ENTRY(_fpreset, ENV, WIN_FP_RESET, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_ftol, FTOL, none, X87, EXPORT_SET_1, 0u) \
    MATH_ENTRY(_ftol2, FTOL, none, X87, EXPORT_SET_22, 0u) \
    MATH_ENTRY(_ftol2_sse, FTOL, none, X87, EXPORT_SET_22, 0u) \
    MATH_ENTRY(_ftol2_sse_excpt, FTOL, none, X87, EXPORT_SET_23, 0u) \
    MATH_ENTRY(_gcvt, TEXT, WIN_TEXT_FORMAT | WIN_TEXT_GENERAL, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_gcvt_s, TEXT, WIN_TEXT_FORMAT | WIN_TEXT_GENERAL | WIN_TEXT_SECURE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_hypot, D2, hypot, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_hypotf, F2, hypotf, C, EXPORT_SET_14, 3u) \
    MATH_ENTRY(_isnan, ISNAN, none, C, EXPORT_SET_9, 0u) \
    MATH_ENTRY(_isnanf, ISNANF, none, C, EXPORT_SET_13, 0u) \
    WIN_MATH_BESSEL(MATH_ENTRY, _j0, D1, WIN_MATH_J0) \
    WIN_MATH_BESSEL(MATH_ENTRY, _j1, D1, WIN_MATH_J1) \
    WIN_MATH_BESSEL(MATH_ENTRY, _jn, ID, WIN_MATH_JN) \
    MATH_ENTRY(_ld_int, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ldclass, CLASS, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_ldexp, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ldlog, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ldpcomp, REFUSE, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_ldpoly, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ldscale, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ldsign, SIGN, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_ldsin, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_ldtest, TEST, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_ldunscale, REFUSE, none, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(_libm_sse2_acos_precise, D1, acos, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_asin_precise, D1, asin, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_atan_precise, D1, atan, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_cos_precise, D1, cos, SSE, EXPORT_SET_16, 1u) \
    MATH_ENTRY(_libm_sse2_exp_precise, D1, exp, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_log10_precise, D1, log10, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_log_precise, D1, log, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_pow_precise, D2, pow, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_libm_sse2_sin_precise, D1, sin, SSE, EXPORT_SET_16, 1u) \
    MATH_ENTRY(_libm_sse2_sqrt_precise, D1, sqrt, SSE, EXPORT_SET_16, 1u) \
    MATH_ENTRY(_libm_sse2_tan_precise, D1, tan, SSE, EXPORT_SET_15, 1u) \
    MATH_ENTRY(_logb, D1, logb, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_logbf, F1, logbf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(_nextafter, D2, nextafter, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_nextafterf, F2, nextafterf, C, EXPORT_SET_13, 2u) \
    MATH_ENTRY(_scalb, DIL, WIN_MATH_SCALB, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_scalbf, FIL, scalblnf, C, EXPORT_SET_13, 2u) \
    MATH_ENTRY(_statusfp, ENV, WIN_FP_STATUS, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(_statusfp2, ENV, WIN_FP_STATUS2, C, UCRT_X86, 1u) \
    MATH_ENTRY(_strtod_l, TEXT, WIN_TEXT_END | WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_strtof_l, TEXT, WIN_TEXT_END | WIN_TEXT_FLOAT | WIN_TEXT_LOCALE | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_strtold_l, TEXT, WIN_TEXT_END | WIN_TEXT_LOCALE | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_wcstod_l, TEXT, WIN_TEXT_END | WIN_TEXT_WIDE | WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    MATH_ENTRY(_wcstof_l, TEXT, WIN_TEXT_END | WIN_TEXT_WIDE | WIN_TEXT_FLOAT | WIN_TEXT_LOCALE | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_wcstold_l, TEXT, WIN_TEXT_END | WIN_TEXT_WIDE | WIN_TEXT_LOCALE | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(_wtof, TEXT, WIN_TEXT_WIDE, C, EXPORT_SET_7, 3u) \
    MATH_ENTRY(_wtof_l, TEXT, WIN_TEXT_WIDE | WIN_TEXT_LOCALE, C, EXPORT_SET_6, 3u) \
    WIN_MATH_BESSEL(MATH_ENTRY, _y0, D1, WIN_MATH_Y0) \
    WIN_MATH_BESSEL(MATH_ENTRY, _y1, D1, WIN_MATH_Y1) \
    WIN_MATH_BESSEL(MATH_ENTRY, _yn, ID, WIN_MATH_YN) \
    MATH_ENTRY(abs, ABS, none, C, EXPORT_SET_18, 0u) \
    MATH_ENTRY(acos, D1, acos, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(acosf, F1, acosf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(acosh, D1, acosh, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(acoshf, F1, acoshf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(acoshl, D1, acosh, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(asin, D1, asin, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(asinf, F1, asinf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(asinh, D1, asinh, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(asinhf, F1, asinhf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(asinhl, D1, asinh, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(atan, D1, atan, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(atan2, D2, atan2, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(atan2f, F2, atan2f, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(atanf, F1, atanf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(atanh, D1, atanh, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(atanhf, F1, atanhf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(atanhl, D1, atanh, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(atof, TEXT, 0u, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(cabs, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cabsf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cabsl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cacos, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cacosf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cacosh, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cacoshf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cacoshl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cacosl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(carg, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cargf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cargl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(casin, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(casinf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(casinh, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(casinhf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(casinhl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(casinl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(catan, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(catanf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(catanh, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(catanhf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(catanhl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(catanl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cbrt, D1, cbrt, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(cbrtf, F1, cbrtf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(cbrtl, D1, cbrt, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ccos, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ccosf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ccosh, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ccoshf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ccoshl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ccosl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ceil, D1, ceil, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(ceilf, F1, ceilf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(cexp, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cexpf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cexpl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cimag, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cimagf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cimagl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(clog, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(clog10, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(clog10f, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(clog10l, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(clogf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(clogl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(conj, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(conjf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(conjl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(copysign, D2, copysign, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(copysignf, F2, copysignf, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(copysignl, D2, copysign, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cos, D1, cos, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(cosf, F1, cosf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(cosh, D1, cosh, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(coshf, F1, coshf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(cpow, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cpowf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cpowl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cproj, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cprojf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(cprojl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(creal, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(crealf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(creall, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csin, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csinf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csinh, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csinhf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csinhl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csinl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csqrt, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csqrtf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(csqrtl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ctan, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ctanf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ctanh, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ctanhf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ctanhl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ctanl, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(difftime, ENV, WIN_FP_DIFF64, C, MSVCRT_X86 | MSVCRT_X64 | MSVCRT_ARM | MSVCRT_ARM64, 0u) \
    MATH_ENTRY(div, DIV, none, C, EXPORT_SET_9, 0u) \
    MATH_ENTRY(erf, D1, erf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(erfc, D1, erfc, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(erfcf, F1, erfcf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(erfcl, D1, erfc, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(erff, F1, erff, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(erfl, D1, erf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(exp, D1, exp, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(exp2, D1, exp2, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(exp2f, F1, exp2f, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(exp2l, D1, exp2, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(expf, F1, expf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(expm1, D1, expm1, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(expm1f, F1, expm1f, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(expm1l, D1, expm1, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fabs, D1, fabs, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(fabsf, F1, fabsf, C, EXPORT_SET_19, 0u) \
    MATH_ENTRY(fdim, D2, fdim, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fdimf, F2, fdimf, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fdiml, D2, fdim, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(feclearexcept, ENV, WIN_FP_CLEAR_EXCEPT, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(fegetenv, ENV, WIN_FP_GETENV, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(fegetexceptflag, ENV, WIN_FP_GETFLAGS, C, (UCRT_X86 | UCRT_X64), 0u) \
    MATH_ENTRY(fegetround, ENV, WIN_FP_GETROUND, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(feholdexcept, ENV, WIN_FP_HOLD, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(fesetenv, ENV, WIN_FP_SETENV, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(fesetexceptflag, ENV, WIN_FP_SETFLAGS, C, (UCRT_X86 | UCRT_X64), 0u) \
    MATH_ENTRY(fesetround, ENV, WIN_FP_SETROUND, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(fetestexcept, ENV, WIN_FP_TEST, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(floor, D1, floor, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(floorf, F1, floorf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(fma, D3, fma, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(fmaf, F3, fmaf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(fmal, D3, fma, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(fmax, D2, fmax, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fmaxf, F2, fmaxf, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fmaxl, D2, fmax, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fmin, D2, fmin, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fminf, F2, fminf, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fminl, D2, fmin, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(fmod, D2, fmod, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(fmodf, F2, fmodf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(frexp, DX, frexp, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(hypot, D2, hypot, C, EXPORT_SET_3, 3u) \
    MATH_ENTRY(ilogb, DJ, ilogb, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ilogbf, FJ, ilogbf, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(ilogbl, DJ, ilogb, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(labs, ABS, none, C, EXPORT_SET_18, 0u) \
    MATH_ENTRY(ldexp, DI, ldexp, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(ldiv, DIV, none, C, EXPORT_SET_9, 0u) \
    MATH_ENTRY(lgamma, D1, lgamma, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lgammaf, F1, lgammaf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lgammal, D1, lgamma, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(llabs, ABSW, none, C, EXPORT_SET_20, 0u) \
    MATH_ENTRY(lldiv, DIVW, none, C, EXPORT_SET_20, 0u) \
    MATH_ENTRY(llrint, DW, llrint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(llrintf, FW, llrintf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(llrintl, DW, llrint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(llround, DW, llround, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(llroundf, FW, llroundf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(llroundl, DW, llround, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(log, D1, log, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(log10, D1, log10, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(log10f, F1, log10f, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(log1p, D1, log1p, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(log1pf, F1, log1pf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(log1pl, D1, log1p, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(log2, D1, log2, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(log2f, F1, log2f, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(log2l, D1, log2, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(logb, D1, logb, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(logbf, F1, logbf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(logbl, D1, logb, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(logf, F1, logf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(lrint, DL, lrint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lrintf, FL, lrintf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lrintl, DL, lrint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lround, DL, lround, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lroundf, FL, lroundf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(lroundl, DL, lround, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(modf, DM, modf, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(modff, FM, modff, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(nan, DN, nan, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nanf, FN, nanf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nanl, DN, nan, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nearbyint, D1, nearbyint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nearbyintf, F1, nearbyintf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nearbyintl, D1, nearbyint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nextafter, D2, nextafter, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nextafterf, F2, nextafterf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nextafterl, D2, nextafter, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nexttoward, D2, nextafter, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nexttowardf, REFUSE, none, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(nexttowardl, D2, nextafter, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(norm, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(normf, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(norml, REFUSE, none, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(pow, D2, pow, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(powf, F2, powf, C, EXPORT_SET_21, 3u) \
    MATH_ENTRY(remainder, D2, remainder, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(remainderf, F2, remainderf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(remainderl, D2, remainder, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(remquo, DQ, remquo, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(remquof, FQ, remquof, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(remquol, DQ, remquo, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(rint, D1, rint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(rintf, F1, rintf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(rintl, D1, rint, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(round, D1, round, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(roundf, F1, roundf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(roundl, D1, round, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(scalbln, DIL, scalbln, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(scalblnf, FIL, scalblnf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(scalblnl, DIL, scalbln, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(scalbn, DI, scalbn, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(scalbnf, FI, scalbnf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(scalbnl, DI, scalbn, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(sin, D1, sin, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(sinf, F1, sinf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(sinh, D1, sinh, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(sinhf, F1, sinhf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(sqrt, D1, sqrt, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(sqrtf, F1, sqrtf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(strtod, TEXT, WIN_TEXT_END, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(strtof, TEXT, WIN_TEXT_END | WIN_TEXT_FLOAT | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(strtold, TEXT, WIN_TEXT_END | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(tan, D1, tan, C, EXPORT_SET_18, 3u) \
    MATH_ENTRY(tanf, F1, tanf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(tanh, D1, tanh, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(tanhf, F1, tanhf, C, EXPORT_SET_17, 2u) \
    MATH_ENTRY(tgamma, D1, tgamma, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(tgammaf, F1, tgammaf, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(tgammal, D1, tgamma, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(trunc, D1, trunc, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(truncf, F1, truncf, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(truncl, D1, trunc, C, EXPORT_SET_2, 0u) \
    MATH_ENTRY(wcstod, TEXT, WIN_TEXT_END | WIN_TEXT_WIDE, C, EXPORT_SET_9, 3u) \
    MATH_ENTRY(wcstof, TEXT, WIN_TEXT_END | WIN_TEXT_WIDE | WIN_TEXT_FLOAT | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u) \
    MATH_ENTRY(wcstold, TEXT, WIN_TEXT_END | WIN_TEXT_WIDE | WIN_TEXT_MODERN, C, EXPORT_SET_2, 3u)

/* MSVC imports have no static C address. Read the typed pointer in the
 * wrapper to keep the compiler from substituting a math intrinsic. */
#define MATH_WRAP_D1(name, fn) \
    static double win_math_host_##name(double a) { double (*volatile call)(double a) = fn; return call(a); }
#define MATH_WRAP_D2(name, fn) \
    static double win_math_host_##name(double a, double b) { double (*volatile call)(double a, double b) = fn; return call(a, b); }
#define MATH_WRAP_D3(name, fn) \
    static double win_math_host_##name(double a, double b, double c) { double (*volatile call)(double a, double b, double c) = fn; return call(a, b, c); }
#define MATH_WRAP_DI(name, fn) \
    static double win_math_host_##name(double a, int b) { double (*volatile call)(double a, int b) = fn; return call(a, b); }
#define MATH_WRAP_DIL(name, fn) \
    static double win_math_host_##name(double a, long b) { double (*volatile call)(double a, long b) = fn; return call(a, b); }
#define MATH_WRAP_ID(name, fn) \
    static double win_math_host_##name(int a, double b) { double (*volatile call)(int a, double b) = fn; return call(a, b); }
#define MATH_WRAP_F1(name, fn) \
    static float win_math_host_##name(float a) { float (*volatile call)(float a) = fn; return call(a); }
#define MATH_WRAP_F2(name, fn) \
    static float win_math_host_##name(float a, float b) { float (*volatile call)(float a, float b) = fn; return call(a, b); }
#define MATH_WRAP_F3(name, fn) \
    static float win_math_host_##name(float a, float b, float c) { float (*volatile call)(float a, float b, float c) = fn; return call(a, b, c); }
#define MATH_WRAP_FI(name, fn) \
    static float win_math_host_##name(float a, int b) { float (*volatile call)(float a, int b) = fn; return call(a, b); }
#define MATH_WRAP_FIL(name, fn) \
    static float win_math_host_##name(float a, long b) { float (*volatile call)(float a, long b) = fn; return call(a, b); }
#define MATH_WRAP_DM(name, fn) \
    static double win_math_host_##name(double a, double *b) { double (*volatile call)(double a, double *b) = fn; return call(a, b); }
#define MATH_WRAP_FM(name, fn) \
    static float win_math_host_##name(float a, float *b) { float (*volatile call)(float a, float *b) = fn; return call(a, b); }
#define MATH_WRAP_DX(name, fn) \
    static double win_math_host_##name(double a, int *b) { double (*volatile call)(double a, int *b) = fn; return call(a, b); }
#define MATH_WRAP_FX(name, fn) \
    static float win_math_host_##name(float a, int *b) { float (*volatile call)(float a, int *b) = fn; return call(a, b); }
#define MATH_WRAP_DQ(name, fn) \
    static double win_math_host_##name(double a, double b, int *c) { double (*volatile call)(double a, double b, int *c) = fn; return call(a, b, c); }
#define MATH_WRAP_FQ(name, fn) \
    static float win_math_host_##name(float a, float b, int *c) { float (*volatile call)(float a, float b, int *c) = fn; return call(a, b, c); }
#define MATH_WRAP_DN(name, fn) \
    static double win_math_host_##name(const char *a) { double (*volatile call)(const char *a) = fn; return call(a); }
#define MATH_WRAP_FN(name, fn) \
    static float win_math_host_##name(const char *a) { float (*volatile call)(const char *a) = fn; return call(a); }
#define MATH_WRAP_DJ(name, fn) \
    static int win_math_host_##name(double a) { int (*volatile call)(double a) = fn; return call(a); }
#define MATH_WRAP_FJ(name, fn) \
    static int win_math_host_##name(float a) { int (*volatile call)(float a) = fn; return call(a); }
#define MATH_WRAP_DL(name, fn) \
    static long win_math_host_##name(double a) { long (*volatile call)(double a) = fn; return call(a); }
#define MATH_WRAP_FL(name, fn) \
    static long win_math_host_##name(float a) { long (*volatile call)(float a) = fn; return call(a); }
#define MATH_WRAP_DW(name, fn) \
    static long long win_math_host_##name(double a) { long long (*volatile call)(double a) = fn; return call(a); }
#define MATH_WRAP_FW(name, fn) \
    static long long win_math_host_##name(float a) { long long (*volatile call)(float a) = fn; return call(a); }
#define MATH_WRAP_ABS(name, fn)
#define MATH_WRAP_ABSW(name, fn)
#define MATH_WRAP_CLASS(name, fn)
#define MATH_WRAP_CLASSF(name, fn)
#define MATH_WRAP_DIV(name, fn)
#define MATH_WRAP_DIVW(name, fn)
static double win_math_host__cabs(win_math_complex value)
{
    return hypot(value.real, value.imaginary);
}

#define MATH_WRAP_CABS(name, fn)
#define MATH_WRAP_TEXT(name, fn)
#define MATH_WRAP_ENV(name, fn)
#define MATH_WRAP_FTOL(name, fn)
#define MATH_WRAP_FINITE(name, fn)
#define MATH_WRAP_FINITEF(name, fn)
#define MATH_WRAP_FPCLASS(name, fn)
#define MATH_WRAP_FPCLASSF(name, fn)
#define MATH_WRAP_ISNAN(name, fn)
#define MATH_WRAP_ISNANF(name, fn)
#define MATH_WRAP_REFUSE(name, fn)
#define MATH_WRAP_SIGN(name, fn)
#define MATH_WRAP_SIGNF(name, fn)
#define MATH_WRAP_TEST(name, fn)
#define MATH_WRAP_TESTF(name, fn)
#define MATH_WRAP(name, kind, fn, abi, mask, isolated) MATH_WRAP_##kind(name, fn)

WIN_MATH_ENTRIES(MATH_WRAP)

#undef MATH_WRAP
#undef MATH_WRAP_ABS
#undef MATH_WRAP_ABSW
#undef MATH_WRAP_CLASS
#undef MATH_WRAP_CLASSF
#undef MATH_WRAP_D1
#undef MATH_WRAP_D2
#undef MATH_WRAP_D3
#undef MATH_WRAP_DI
#undef MATH_WRAP_DIL
#undef MATH_WRAP_DIV
#undef MATH_WRAP_DIVW
#undef MATH_WRAP_CABS
#undef MATH_WRAP_TEXT
#undef MATH_WRAP_ENV
#undef MATH_WRAP_FTOL
#undef MATH_WRAP_DJ
#undef MATH_WRAP_DL
#undef MATH_WRAP_DM
#undef MATH_WRAP_DN
#undef MATH_WRAP_DQ
#undef MATH_WRAP_DW
#undef MATH_WRAP_DX
#undef MATH_WRAP_F1
#undef MATH_WRAP_F2
#undef MATH_WRAP_F3
#undef MATH_WRAP_FI
#undef MATH_WRAP_FIL
#undef MATH_WRAP_FINITE
#undef MATH_WRAP_FINITEF
#undef MATH_WRAP_FJ
#undef MATH_WRAP_FL
#undef MATH_WRAP_FM
#undef MATH_WRAP_FN
#undef MATH_WRAP_FPCLASS
#undef MATH_WRAP_FPCLASSF
#undef MATH_WRAP_FQ
#undef MATH_WRAP_FW
#undef MATH_WRAP_ID
#undef MATH_WRAP_ISNAN
#undef MATH_WRAP_ISNANF
#undef MATH_WRAP_REFUSE
#undef MATH_WRAP_SIGN
#undef MATH_WRAP_SIGNF
#undef MATH_WRAP_TEST
#undef MATH_WRAP_TESTF

static const win_crt_math win_crt_math_table[] = {
    WIN_MATH_ENTRIES(MATH_ENTRY)
};

#undef EXPORT_SET_0
#undef EXPORT_SET_1
#undef EXPORT_SET_2
#undef EXPORT_SET_3
#undef EXPORT_SET_4
#undef EXPORT_SET_5
#undef EXPORT_SET_6
#undef EXPORT_SET_7
#undef EXPORT_SET_8
#undef EXPORT_SET_9
#undef EXPORT_SET_10
#undef EXPORT_SET_11
#undef EXPORT_SET_12
#undef EXPORT_SET_13
#undef EXPORT_SET_14
#undef EXPORT_SET_15
#undef EXPORT_SET_16
#undef EXPORT_SET_17
#undef EXPORT_SET_18
#undef EXPORT_SET_19
#undef EXPORT_SET_20
#undef EXPORT_SET_21
#undef EXPORT_SET_22
#undef EXPORT_SET_23
#undef MATH_HOST_D1
#undef MATH_HOST_D2
#undef MATH_HOST_D3
#undef MATH_HOST_DI
#undef MATH_HOST_DIL
#undef MATH_HOST_ID
#undef MATH_HOST_F1
#undef MATH_HOST_F2
#undef MATH_HOST_F3
#undef MATH_HOST_FI
#undef MATH_HOST_FIL
#undef MATH_HOST_DM
#undef MATH_HOST_FM
#undef MATH_HOST_DX
#undef MATH_HOST_FX
#undef MATH_HOST_DQ
#undef MATH_HOST_FQ
#undef MATH_HOST_DN
#undef MATH_HOST_FN
#undef MATH_HOST_DJ
#undef MATH_HOST_FJ
#undef MATH_HOST_DL
#undef MATH_HOST_FL
#undef MATH_HOST_DW
#undef MATH_HOST_FW
#undef MATH_HOST_ISNAN
#undef MATH_HOST_ISNANF
#undef MATH_HOST_FINITE
#undef MATH_HOST_FINITEF
#undef MATH_HOST_FPCLASS
#undef MATH_HOST_FPCLASSF
#undef MATH_HOST_CLASS
#undef MATH_HOST_CLASSF
#undef MATH_HOST_SIGN
#undef MATH_HOST_SIGNF
#undef MATH_HOST_TEST
#undef MATH_HOST_TESTF
#undef MATH_HOST_ABS
#undef MATH_HOST_ABSW
#undef MATH_HOST_DIV
#undef MATH_HOST_DIVW
#undef MATH_HOST_CABS
#undef MATH_HOST_TEXT
#undef MATH_HOST_ENV
#undef MATH_HOST_FTOL
#undef MATH_HOST_REFUSE
#undef WIN_MATH_ENTRIES
#undef MATH_ENTRY

static const win_crt_math *win_math_find(const char *name)
{
    size_t first = 0u, end = sizeof(win_crt_math_table) / sizeof(*win_crt_math_table);
    while (first < end) {
        const size_t middle = first + (end - first) / 2u;
        const int cmp = strcmp(name, win_crt_math_table[middle].name);
        if (cmp == 0) return &win_crt_math_table[middle];
        if (cmp < 0) end = middle;
        else first = middle + 1u;
    }
    return NULL;
}

static uint32_t win_math_module(const xxemul *emulator, const char *module)
{
    static const struct {
        const char *name;
        const char *debug;
        uint32_t mask[4];
    } modules[] = {
        {"ucrtbase.dll", "ucrtbased.dll", {UCRT_X86, UCRT_X64, UCRT_ARM, UCRT_ARM64}},
        {"msvcrt.dll", "msvcrtd.dll", {MSVCRT_X86, MSVCRT_X64, MSVCRT_ARM, MSVCRT_ARM64}},
        {"ntdll.dll", NULL, {NTDLL_X86, NTDLL_X64, NTDLL_ARM, NTDLL_ARM64}},
        {"crtdll.dll", NULL, {CRTDLL_X86, 0u, 0u, 0u}},
        {"msvcr70.dll", "msvcr70d.dll", {VC70_X86, 0u, 0u, 0u}},
        {"msvcr71.dll", "msvcr71d.dll", {VC71_X86, 0u, 0u, 0u}},
        {"msvcr80.dll", "msvcr80d.dll", {VC80_X86, VC80_X64, 0u, 0u}},
        {"msvcr90.dll", "msvcr90d.dll", {VC90_X86, VC90_X64, 0u, 0u}},
        {"msvcr100.dll", "msvcr100d.dll", {VC100_X86, VC100_X64, 0u, 0u}},
        {"msvcr110.dll", "msvcr110d.dll", {VC110_X86, VC110_X64, VC110_ARM, 0u}},
        {"msvcr120.dll", "msvcr120d.dll", {VC120_X86, VC120_X64, VC120_ARM, 0u}}
    };
    unsigned arch;
    if (emulator->arch == XXEMUL_ARCH_ARM) arch = win_word_size(emulator) == 8u ? 3u : 2u;
    else if (emulator->arch == XXEMUL_ARCH_X86) arch = win_word_size(emulator) == 8u ? 1u : 0u;
    else return 0u;
    for (size_t i = 0u; i < sizeof(modules) / sizeof(*modules); ++i)
        if (win_equal(module, modules[i].name) || (modules[i].debug && win_equal(module, modules[i].debug)))
            return modules[i].mask[arch] || win_equal(module, "ntdll.dll") ?
                modules[i].mask[arch] | (UINT32_C(1) << 31u) : 0u;
    return 0u;
}

static int win_math_ucrt(const char *module)
{
    return win_prefix(module, "ucrtbase") || win_prefix(module, "api-ms-win-crt-");
}

static int win_math_crt_name(const char *module)
{
    return win_math_ucrt(module) || win_prefix(module, "msvcr") || win_equal(module, "crtdll.dll");
}

static int win_math_msvcrt(const char *module)
{
    return win_equal(module, "msvcrt.dll") || win_equal(module, "msvcrtd.dll");
}

static int win_math_fallback(const xxemul *emulator, const win_crt_math *math)
{
    /* A lazy import has no authoritative export list. Use the same calling
     * convention as a known runtime on this processor. Older CRT names and
     * forwarded exports can arrive here without a matching CRT profile. */
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        const uint32_t mask = win_word_size(emulator) == 8u ? UCRT_ARM64 | MSVCRT_ARM64 :
            UCRT_ARM | MSVCRT_ARM | VC110_ARM | VC120_ARM;
        return (math->exports & mask) != 0u;
    }
    if (emulator->arch == XXEMUL_ARCH_X86) {
        const uint32_t mask = win_word_size(emulator) == 8u ?
            UCRT_X64 | MSVCRT_X64 | NTDLL_X64 | VC80_X64 | VC90_X64 | VC100_X64 | VC110_X64 | VC120_X64 :
            UCRT_X86 | MSVCRT_X86 | NTDLL_X86 | CRTDLL_X86 | VC70_X86 | VC71_X86 |
            VC80_X86 | VC90_X86 | VC100_X86 | VC110_X86 | VC120_X86;
        return (math->exports & mask) != 0u;
    }
    return 0;
}

