/* SPDX-License-Identifier: MIT */

/* Windows fenv_t contains two 32-bit words. Its low half combines the
 * units' status and control bits. The upper bytes preserve them separately. */
static uint32_t win_fenv_compact(unsigned flags)
{
    return (win_crt_fp_flags(flags) & 0x1fu) | ((flags & 2u) << 4u);
}

static unsigned win_fenv_raw(uint32_t flags)
{
    return win_crt_fp_raw_flags(flags & 0x1fu) | ((flags >> 4u) & 2u);
}

static uint32_t win_fenv_excepts(const xxemul *e, int x87)
{
    const uint32_t a = x87 ? win_fenv_compact(e->x87_status) : 0u;
    const uint32_t b = win_fenv_compact(e->x86_mxcsr);
    return (b << 24u) | (a << 16u) | a | b;
}

static uint32_t win_fenv_control(const xxemul *e, int x87)
{
    const uint32_t a = x87 ? win_fenv_compact(e->x87_control) | ((e->x87_control >> 4u) & 0xc0u) : 0u;
    const uint32_t b = win_fenv_compact(e->x86_mxcsr >> 7u) | ((e->x86_mxcsr >> 7u) & 0xc0u);
    const unsigned precision = (e->x87_control >> 8u) & 3u;
    const unsigned denormal = ((e->x86_mxcsr >> 6u) & 1u) | ((e->x86_mxcsr >> 14u) & 2u);
    static const unsigned dn[] = {0u, 0x800u, 0xc00u, 0x400u};
    return (b << 24u) | (a << 16u) | ((a | b) & 0x3fu) | (((a | b) & 0xc0u) << 2u) | dn[denormal] |
        (x87 ? (precision == 2u ? 0x1000u : precision == 0u ? 0x2000u : 0u) |
               ((e->x87_control & 0x1000u) << 2u) : 0u);
}

static void win_fenv_clear(xxemul *e, int x87, unsigned bits)
{
    if (x87) {
        e->x87_status &= (uint16_t)~bits;
        if (!(e->x87_status & (uint16_t)~e->x87_control & 0x3fu))
            e->x87_status &= 0x7f7fu;
    }
    e->x86_mxcsr &= ~(uint32_t)(bits & 0x3fu);
}

static void win_fenv_restore(xxemul *e, int x87, uint32_t control, uint32_t flags)
{
    static const uint32_t denormal[] = {0u, 0x8040u, 0x0040u, 0x8000u};
    const uint32_t sse = control >> 24u, x87_ctl = (control >> 16u) & 0xffu;
    e->x86_mxcsr = (e->x86_mxcsr & ~UINT32_C(0xffff)) | (win_fenv_raw(sse) << 7u) |
        ((sse & 0xc0u) << 7u) | denormal[(control >> 10u) & 3u] | win_fenv_raw(flags >> 24u);
    if (x87) {
        unsigned precision = (control >> 12u) & 3u;
        precision = precision == 0u ? 0x300u : precision == 1u ? 0x200u : 0u;
        e->x87_control = (uint16_t)((e->x87_control & ~0x1f3fu) | ((control >> 2u) & 0x1000u) |
            precision | ((x87_ctl & 0xc0u) << 4u) | win_fenv_raw(x87_ctl));
        win_fenv_clear(e, 1, 0xffu);
        /* Clearing the x87 unit above also clears SSE. Restore its flags. */
        e->x86_mxcsr |= win_fenv_raw(flags >> 24u);
        win_crt_raise_x87(e, (uint16_t)win_fenv_raw(flags >> 16u));
    }
}

static xxemul_status win_fenv_arm(xxemul_windows *process, win_crt_fp_operation op,
                                 const uint64_t args[6], uint64_t *result)
{
    xxemul *e = process->emulator;
    uint32_t *control = win_word_size(e) == 4u ? &e->arm.fpsr : &e->arm.fpcr;
    static const unsigned modes[] = {0u, 2u, 1u, 3u};
    const unsigned status = e->arm.fpsr & 0x9fu;
    const unsigned x86_status = ((status & 0x1eu) << 1u) | ((status & 0x80u) >> 6u) | (status & 1u);
    uint32_t round = modes[(*control >> 22u) & 3u] << 8u;
    unsigned enabled = (*control >> 8u) & 0x9fu;
    unsigned masked = ~(((enabled & 0x1eu) << 1u) | ((enabled & 0x80u) >> 6u) | (enabled & 1u)) & 0x3fu;
    *result = 0u;
    switch (op) {
        case WIN_FP_CONTROL:
        case WIN_FP_CONTROL87:
        case WIN_FP_CONTROL_S: {
            const int safe = op == WIN_FP_CONTROL_S;
            const uint32_t requested = (uint32_t)args[safe];
            const uint32_t supported = WIN_CRT_FP_ROUNDING | WIN_CRT_FP_EXCEPTIONS |
                WIN_CRT_FP_DENORMAL | WIN_CRT_FP_PRECISION | WIN_CRT_FP_AFFINE;
            const int invalid = safe && (requested & (uint32_t)args[safe + 1] & ~supported) != 0u;
            uint32_t mask = (uint32_t)args[safe + 1] &
                (WIN_CRT_FP_ROUNDING | WIN_CRT_FP_EXCEPTIONS | WIN_CRT_FP_DENORMAL);
            if (invalid) mask = 0u;
            if (op != WIN_FP_CONTROL87) mask &= ~UINT32_C(0x80000);
            const uint32_t current = round | win_crt_fp_flags(masked) | ((*control & 0x1000000u) ? 0x1000000u : 0u);
            const uint32_t updated = (current & ~mask) | (requested & mask);
            enabled = win_math_arm_flags((uint16_t)(~win_crt_fp_raw_flags(updated) & 0x3fu));
            *control = (*control & ~UINT32_C(0x01c09f00)) | (enabled << 8u) |
                (modes[(updated >> 8u) & 3u] << 22u) | ((updated & WIN_CRT_FP_DENORMAL) ? 0x1000000u : 0u);
            if (!safe) *result = updated;
            else if (args[0] && !win_store(process, args[0], 4u, updated)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (invalid) {
                *result = 22u;
                return win_crt_errno(process, 22u);
            }
            break;
        }
        case WIN_FP_CLEAR:
        case WIN_FP_STATUS:
            *result = win_crt_fp_flags(x86_status);
            if (op == WIN_FP_CLEAR) e->arm.fpsr &= ~UINT32_C(0x9f);
            break;
        case WIN_FP_RESET:
            *control = 0u;
            e->arm.fpsr = 0u;
            break;
        case WIN_FP_GETROUND:
            *result = round;
            break;
        case WIN_FP_SETROUND:
            if (args[0] & ~UINT64_C(0x300)) *result = 1u;
            else *control = (*control & ~UINT32_C(0xc00000)) | (modes[(args[0] >> 8u) & 3u] << 22u);
            break;
        case WIN_FP_HOLD:
        case WIN_FP_GETENV:
            if (op == WIN_FP_HOLD && enabled) {
                *result = 1u;
                break;
            }
            if (!win_store(process, args[0], 8u, ((uint64_t)win_fenv_compact(x86_status) << 32u) |
                           round | win_fenv_compact(masked))) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (op == WIN_FP_HOLD) e->arm.fpsr &= ~UINT32_C(0x9f);
            break;
        case WIN_FP_SETENV: {
            uint64_t environment;
            if (!win_load(process, args[0], 8u, &environment)) return XXEMUL_STATUS_ADDRESS_FAULT;
            enabled = win_math_arm_flags((uint16_t)(~win_fenv_raw((uint32_t)environment) & 0x3fu));
            *control = (*control & ~UINT32_C(0xc09f00)) | (enabled << 8u) |
                (modes[(environment >> 8u) & 3u] << 22u);
            e->arm.fpsr = (e->arm.fpsr & ~UINT32_C(0x9f)) |
                win_math_arm_flags((uint16_t)win_fenv_raw((uint32_t)(environment >> 32u)));
            break;
        }
        case WIN_FP_TEST:
            *result = win_crt_fp_flags(x86_status) & (uint32_t)args[0] & 0x1fu;
            break;
        case WIN_FP_CLEAR_EXCEPT:
            e->arm.fpsr &= ~(uint32_t)win_math_arm_flags((uint16_t)win_crt_fp_raw_flags((uint32_t)args[0] & 0x1fu));
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

static uint64_t win_fenv_difference_bits(xxemul *e, int64_t difference)
{
    const int negative = difference < 0;
    const uint64_t magnitude = negative ? 0u - (uint64_t)difference : (uint64_t)difference;
    if (magnitude <= UINT64_C(0x20000000000000)) return win_math_double_bits((double)difference);

    /* A time difference fits in an int64_t. Encode the integer directly
     * when it needs rounding, so neither the mode nor status of the host
     * thread affects the guest. */
    const int narrow = win_word_size(e) == 4u;
    unsigned mode;
    if (e->arch == XXEMUL_ARCH_ARM) {
        const unsigned rc = ((narrow ? e->arm.fpsr : e->arm.fpcr) >> 22u) & 3u;
        mode = ((rc & 1u) << 1u) | ((rc & 2u) >> 1u);
    } else {
        mode = narrow ? (e->x87_control >> 10u) & 3u : (e->x86_mxcsr >> 13u) & 3u;
    }
    unsigned discarded = 0u;
    uint64_t significand = magnitude;
    while (significand >= UINT64_C(0x20000000000000)) {
        significand >>= 1u;
        ++discarded;
    }
    const uint64_t tail = magnitude - (significand << discarded);
    if (tail) {
        const uint64_t halfway = UINT64_C(1) << (discarded - 1u);
        const int round_up = mode == 0u ? tail > halfway || (tail == halfway && (significand & 1u)) :
                             mode == 1u ? negative : mode == 2u && !negative;
        if (round_up && ++significand == UINT64_C(0x20000000000000)) {
            significand >>= 1u;
            ++discarded;
        }
        if (e->arch == XXEMUL_ARCH_ARM) e->arm.fpsr |= 0x10u;
        else if (narrow) win_crt_raise_x87(e, 0x20u);
        else e->x86_mxcsr |= 0x20u;
    }
    return ((uint64_t)negative << 63u) | ((uint64_t)(1023u + 52u + discarded) << 52u) |
        (significand & UINT64_C(0x000fffffffffffff));
}

static xxemul_status win_crt_environment_call(xxemul_windows *process, const win_api *api, uint64_t *result)
{
    static const win_math_signature signatures[] = {
        [WIN_FP_CONTROL] = {WIN_MATH_I32, {WIN_MATH_I32, WIN_MATH_I32}},
        [WIN_FP_CONTROL87] = {WIN_MATH_I32, {WIN_MATH_I32, WIN_MATH_I32}},
        [WIN_FP_CONTROL2] = {WIN_MATH_I32, {WIN_MATH_I32, WIN_MATH_I32, WIN_MATH_PTR, WIN_MATH_PTR}},
        [WIN_FP_CONTROL_S] = {WIN_MATH_I32, {WIN_MATH_PTR, WIN_MATH_I32, WIN_MATH_I32}},
        [WIN_FP_STATUS2] = {WIN_MATH_I32, {WIN_MATH_PTR, WIN_MATH_PTR}},
        [WIN_FP_SETROUND] = {WIN_MATH_I32, {WIN_MATH_I32}},
        [WIN_FP_GETENV] = {WIN_MATH_I32, {WIN_MATH_PTR}},
        [WIN_FP_SETENV] = {WIN_MATH_I32, {WIN_MATH_PTR}},
        [WIN_FP_HOLD] = {WIN_MATH_I32, {WIN_MATH_PTR}},
        [WIN_FP_TEST] = {WIN_MATH_I32, {WIN_MATH_I32}},
        [WIN_FP_CLEAR_EXCEPT] = {WIN_MATH_I32, {WIN_MATH_I32}},
        [WIN_FP_GETFLAGS] = {WIN_MATH_I32, {WIN_MATH_PTR, WIN_MATH_I32}},
        [WIN_FP_SETFLAGS] = {WIN_MATH_I32, {WIN_MATH_PTR, WIN_MATH_I32}},
        [WIN_FP_DIFF32] = {WIN_MATH_F64, {WIN_MATH_I32, WIN_MATH_I32}},
        [WIN_FP_DIFF64] = {WIN_MATH_F64, {WIN_MATH_I64, WIN_MATH_I64}},
    };
    xxemul *e = process->emulator;
    const int arm = e->arch == XXEMUL_ARCH_ARM;
    const int narrow = win_word_size(e) == 4u;
    const int x87 = !arm && narrow;
    const int legacy = win_math_msvcrt(api->module);
    win_crt_fp_operation op = (win_crt_fp_operation)api->math->host.text;
    uint64_t args[6] = {0}, hidden;
    if (op == WIN_FP_DIFF64 && narrow && !strcmp(api->math->name, "difftime")) op = WIN_FP_DIFF32;
    const win_math_signature *signature = &signatures[op];
    xxemul_status status = win_math_read(process, api->math, signature, args, &hidden);
    if (status != XXEMUL_STATUS_OK) return status;
    if (op == WIN_FP_DIFF32 || op == WIN_FP_DIFF64) {
        const int64_t a = op == WIN_FP_DIFF32 ? (int32_t)args[0] : (int64_t)args[0];
        const int64_t b = op == WIN_FP_DIFF32 ? (int32_t)args[1] : (int64_t)args[1];
        const int invalid = a < 0 || b < 0;
        if (invalid) {
            status = win_crt_errno(process, 22u);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        const uint64_t difference = invalid ? 0u : win_fenv_difference_bits(e, a - b);
        return win_math_write(process, api, signature, difference, 0u, hidden, result);
    }
    if (arm) return win_fenv_arm(process, op, args, result);
    *result = 0u;
    switch (op) {
        case WIN_FP_CONTROL:
        case WIN_FP_CONTROL87:
        case WIN_FP_CONTROL_S: {
            const int safe = op == WIN_FP_CONTROL_S;
            const uint32_t value = (uint32_t)args[safe];
            uint32_t mask = (uint32_t)args[safe + 1];
            const uint32_t supported = WIN_CRT_FP_ROUNDING | WIN_CRT_FP_EXCEPTIONS |
                WIN_CRT_FP_DENORMAL | WIN_CRT_FP_PRECISION | WIN_CRT_FP_AFFINE;
            const int invalid = safe && (value & mask & ~supported) != 0u;
            if (invalid) mask = 0u;
            if (op != WIN_FP_CONTROL87) mask &= ~UINT32_C(0x80000);
            const uint32_t current = win_crt_control87(e, value, mask, x87, 1, NULL, NULL);
            if (!safe) *result = current;
            else if (args[0] && !win_store(process, args[0], 4u, current)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (invalid) {
                *result = 22u;
                return win_crt_errno(process, 22u);
            }
            break;
        }
        case WIN_FP_CONTROL2: {
            uint32_t a, b;
            (void)win_crt_control87(e, (uint32_t)args[0], (uint32_t)args[1], args[2] != 0u, args[3] != 0u, &a, &b);
            if ((args[2] && !win_store(process, args[2], 4u, a)) ||
                (args[3] && !win_store(process, args[3], 4u, b))) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1u;
            break;
        }
        case WIN_FP_CLEAR:
        case WIN_FP_STATUS: {
            const unsigned flags = (x87 ? e->x87_status : 0u) |
                (op == WIN_FP_CLEAR && x87 && legacy ? 0u : e->x86_mxcsr);
            *result = win_crt_fp_flags(flags);
            if (op == WIN_FP_CLEAR) win_fenv_clear(e, x87, 0xffu);
            break;
        }
        case WIN_FP_STATUS2:
            if ((args[0] && !win_store(process, args[0], 4u, win_crt_fp_flags(e->x87_status))) ||
                (args[1] && !win_store(process, args[1], 4u, win_crt_fp_flags(e->x86_mxcsr))))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            break;
        case WIN_FP_RESET:
#if XXEMUL_ENABLE_X86
            if (x87) {
                xxemul_x86_reset_x87(e);
                e->x87_control = XXEMUL_WINDOWS_X87_CONTROL;
            }
#endif
            e->x86_mxcsr = 0x1f80u;
            break;
        case WIN_FP_GETROUND:
            *result = (e->x86_mxcsr >> 5u) & WIN_CRT_FP_ROUNDING;
            if (x87 && ((e->x87_control >> 2u) & WIN_CRT_FP_ROUNDING) != *result) *result = UINT32_MAX;
            break;
        case WIN_FP_SETROUND:
            if (args[0] & ~UINT64_C(0x300)) *result = 1u;
            else (void)win_crt_control87(e, (uint32_t)args[0], WIN_CRT_FP_ROUNDING, x87, 1, NULL, NULL);
            break;
        case WIN_FP_HOLD:
        case WIN_FP_GETENV: {
            const uint32_t control = win_fenv_control(e, x87);
            if (!win_store(process, args[0], 8u, ((uint64_t)win_fenv_excepts(e, x87) << 32u) | control))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (op == WIN_FP_HOLD) {
                /* The saved low word combines the two units' masks on x86.
                 * The environment is saved even if the mask check fails. */
                if ((control & 0x1fu) != 0x1fu) *result = 1u;
                else win_fenv_clear(e, x87, 0xffu);
            }
            break;
        }
        case WIN_FP_SETENV: {
            uint64_t environment;
            if (!win_load(process, args[0], 8u, &environment)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_fenv_restore(e, x87, (uint32_t)environment, (uint32_t)(environment >> 32u));
            if (environment == UINT64_MAX) *result = 1u;
            break;
        }
        case WIN_FP_GETFLAGS:
        case WIN_FP_SETFLAGS: {
            const uint32_t mask = (uint32_t)args[1] & 0x1fu;
            const uint32_t encoded_mask = mask | (mask << 16u) | (mask << 24u);
            if (op == WIN_FP_GETFLAGS) {
                if (!win_store(process, args[0], 4u, win_fenv_excepts(e, x87) & encoded_mask))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                break;
            }
            uint64_t raw;
            if (!win_load(process, args[0], 4u, &raw)) return XXEMUL_STATUS_ADDRESS_FAULT;
            const uint32_t flags = (uint32_t)raw & encoded_mask;
            const uint32_t a = x87 ? (flags >> 16u) & mask : 0u, b = (flags >> 24u) & mask;
            if ((flags & mask) != (a | b)) {
                *result = 1u;
                break;
            }
            win_fenv_clear(e, x87, win_fenv_raw(mask));
            e->x86_mxcsr |= win_fenv_raw(b);
            if (x87) win_crt_raise_x87(e, (uint16_t)win_fenv_raw(a));
            break;
        }
        case WIN_FP_TEST:
            *result = win_crt_fp_flags((x87 ? e->x87_status : 0u) | e->x86_mxcsr) & (uint32_t)args[0] & 0x1fu;
            break;
        case WIN_FP_CLEAR_EXCEPT:
            win_fenv_clear(e, x87, win_crt_fp_raw_flags((uint32_t)args[0] & 0x1fu));
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}
