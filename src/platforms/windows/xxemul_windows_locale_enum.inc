/* SPDX-License-Identifier: MIT */

_Static_assert(WIN_ERROR_INFO_THUNK_OFFSET + 2u * sizeof(win_error_info_abi) * WIN_THUNK_STRIDE <= WIN_LOCALE_ENUM_RETURN_OFFSET &&
                   WIN_LOCALE_ENUM_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET,
               "Locale enumeration callback return must have a private runtime slot");

enum { WIN_LCID_INSTALLED = 1u, WIN_LCID_SUPPORTED = 2u, WIN_LCID_ALTERNATE_SORTS = 4u };

/* LCID enumeration order recorded on Windows 11 build 26100 with both normal
 * and alternate sorts selected. The Windows 10 and 11 profiles share this
 * enumeration table. Locale information services still model en-US. */
static const uint32_t win_locale_enum_modern[] = {
    0x0436u, 0x045eu, 0x3801u, 0x3c01u, 0x1401u, 0x0c01u, 0x0801u, 0x2c01u,
    0x3401u, 0x3001u, 0x1001u, 0x1801u, 0x2001u, 0x4001u, 0x0401u, 0x2801u,
    0x1c01u, 0x2401u, 0x047au, 0x044du, 0x082cu, 0x042cu, 0x046du, 0x0423u,
    0x0402u, 0x0466u, 0x0845u, 0x0445u, 0x0451u, 0x047eu, 0x201au, 0x141au,
    0x0403u, 0x0803u, 0x045cu, 0x0483u, 0x0405u, 0x0452u, 0x0406u, 0x0c07u,
    0x0807u, 0x0407u, 0x10407u, 0x1407u, 0x1007u, 0x082eu, 0x0465u, 0x0c51u,
    0x0408u, 0x2409u, 0x4c09u, 0x0c09u, 0x2809u, 0x1009u, 0x0809u, 0x3c09u,
    0x3809u, 0x1809u, 0x4009u, 0x2009u, 0x4409u, 0x1409u, 0x3409u, 0x4809u,
    0x2c09u, 0x0409u, 0x1c09u, 0x3009u, 0x580au, 0x2c0au, 0x400au, 0x340au,
    0x240au, 0x140au, 0x5c0au, 0x1c0au, 0x300au, 0x0c0au, 0x040au, 0x100au,
    0x480au, 0x080au, 0x4c0au, 0x180au, 0x280au, 0x500au, 0x3c0au, 0x440au,
    0x540au, 0x380au, 0x200au, 0x0425u, 0x042du, 0x048cu, 0x0429u, 0x0467u,
    0x0867u, 0x040bu, 0x0464u, 0x0438u, 0x1c0cu, 0x080cu, 0x0c0cu, 0x240cu,
    0x100cu, 0x300cu, 0x2c0cu, 0x040cu, 0x3c0cu, 0x140cu, 0x380cu, 0x180cu,
    0x340cu, 0x200cu, 0x280cu, 0x0462u, 0x083cu, 0x0491u, 0x0456u, 0x0474u,
    0x0484u, 0x0447u, 0x0468u, 0x0475u, 0x040du, 0x0439u, 0x101au, 0x041au,
    0x042eu, 0x040eu, 0x1040eu, 0x042bu, 0x0469u, 0x0421u, 0x0470u, 0x0478u,
    0x040fu, 0x0810u, 0x0410u, 0x045du, 0x085du, 0x0411u, 0x40411u, 0x0437u,
    0x10437u, 0x043fu, 0x046fu, 0x0453u, 0x044bu, 0x0412u, 0x0457u, 0x0471u,
    0x0860u, 0x0492u, 0x0440u, 0x0476u, 0x046eu, 0x0454u, 0x0427u, 0x0426u,
    0x0481u, 0x042fu, 0x044cu, 0x0450u, 0x0850u, 0x0c50u, 0x0458u, 0x047cu,
    0x044eu, 0x083eu, 0x043eu, 0x043au, 0x0455u, 0x0414u, 0x0861u, 0x0461u,
    0x0813u, 0x0413u, 0x0814u, 0x046cu, 0x0482u, 0x0472u, 0x0448u, 0x0846u,
    0x0446u, 0x0479u, 0x0415u, 0x0463u, 0x0416u, 0x0816u, 0x0486u, 0x046bu,
    0x086bu, 0x0c6bu, 0x0417u, 0x0818u, 0x0418u, 0x0819u, 0x0419u, 0x0487u,
    0x044fu, 0x0485u, 0x0859u, 0x0459u, 0x0c3bu, 0x043bu, 0x083bu, 0x045bu,
    0x041bu, 0x0424u, 0x183bu, 0x1c3bu, 0x103bu, 0x143bu, 0x243bu, 0x203bu,
    0x0477u, 0x041cu, 0x1c1au, 0x301au, 0x281au, 0x181au, 0x2c1au, 0x241au,
    0x0430u, 0x081du, 0x041du, 0x0441u, 0x045au, 0x0449u, 0x0849u, 0x044au,
    0x0428u, 0x041eu, 0x0873u, 0x0473u, 0x0442u, 0x0832u, 0x0432u, 0x041fu,
    0x0431u, 0x0444u, 0x045fu, 0x085fu, 0x105fu, 0x0480u, 0x0422u, 0x0820u,
    0x0420u, 0x0843u, 0x0443u, 0x0433u, 0x042au, 0x0488u, 0x1007fu, 0x0434u,
    0x043du, 0x046au, 0x0804u, 0x50804u, 0x20804u, 0x0c04u, 0x40c04u, 0x1404u,
    0x41404u, 0x21404u, 0x1004u, 0x51004u, 0x21004u, 0x0404u, 0x30404u, 0x40404u,
    0x0435u
};

static uint32_t win_locale_enum_next(const xxemul_windows *process, win_locale_enum_frame *frame)
{
    if (frame->extended) {
        /* Advertise the supported format locales by name. */
        while (frame->cursor < 3u) {
            uint32_t idx = frame->cursor++;
            uint32_t lcid = idx == 0u ? WIN_NLS_ENGLISH : idx == 1u ? WIN_NLS_GERMAN : WIN_NLS_INVARIANT;
            if ((frame->flags & 15u) && !(frame->flags & 1u)) continue;
            uint32_t kind = lcid == WIN_NLS_INVARIANT ? 0x10u : 0x20u;
            if (!(frame->flags & 0x30u) || (frame->flags & kind)) return lcid;
        }
        return 0u;
    }
    if (frame->wide || win_version(process)->major < 10u)
        return frame->cursor++ == 0u && frame->flags != WIN_LCID_ALTERNATE_SORTS ? WIN_DEFAULT_LANGID : 0u;
    while (frame->cursor < sizeof(win_locale_enum_modern) / sizeof(*win_locale_enum_modern)) {
        const uint32_t lcid = win_locale_enum_modern[frame->cursor++];
        if (lcid >> 16u ? (frame->flags & WIN_LCID_ALTERNATE_SORTS) != 0u : frame->flags != WIN_LCID_ALTERNATE_SORTS)
            return lcid;
    }
    return 0u;
}

static void win_locale_enum_info(xxemul *emulator, xxemul_step_info *info, uint64_t ip)
{
    if (!info) return;
    memset(info, 0, sizeof(*info));
    info->address = ip;
    info->next_address = emulator->arch == XXEMUL_ARCH_ARM ? emulator->arm.pc : emulator->x86.ip;
    info->size = emulator->arch == XXEMUL_ARCH_ARM ? 4u : 1u;
}

static void win_locale_enum_return(xxemul_windows *process, uint64_t return_ip, unsigned value, int extended)
{
    xxemul *emulator = process->emulator;
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        emulator->arm.gpr[0] = value;
        win_arm_branch(emulator, return_ip);
    } else {
        emulator->x86.gpr[XXEMUL_X86_RAX] = value;
        emulator->x86.gpr[XXEMUL_X86_RSP] += win_word_size(emulator) == 8u ? 8u : extended ? 20u : 12u;
        emulator->x86.ip = return_ip;
    }
}

static xxemul_status win_locale_enum_invoke(xxemul_windows *process, const win_locale_enum_frame *frame, uint32_t value)
{
    xxemul *emulator = process->emulator;
    const uint8_t width = win_word_size(emulator);
    const int arm = emulator->arch == XXEMUL_ARCH_ARM;
    const uint64_t text = frame->call_sp + (!arm && width == 8u ? 48u : frame->extended ? 16u : 8u);
    char lcid[9];
    if (frame->extended) (void)win_copy(lcid, sizeof(lcid), value == WIN_NLS_ENGLISH ? "en-US" : value == WIN_NLS_GERMAN ? "de-DE" : "");
    else (void)snprintf(lcid, sizeof(lcid), "%08lx", (unsigned long)value);
    if (!(frame->wide ? win_write_wide(process, text, lcid, sizeof(lcid)) : win_write(process, text, lcid, sizeof(lcid))))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t params[] = {text, value == WIN_NLS_INVARIANT ? 0x11u : 0x21u, frame->parameter};
    if (arm) return win_arm_invoke(process, frame->call_sp, frame->callback, WIN_LOCALE_ENUM_RETURN_OFFSET, params, frame->extended ? 3u : 1u);
    if (!xxemul_windows_memory_access(process, frame->callback, 1u, 8u, 1) ||
        !win_store(process, frame->call_sp, width, process->runtime_base + WIN_LOCALE_ENUM_RETURN_OFFSET) ||
        (width == 4u && !win_store(process, frame->call_sp + 4u, width, text))) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp;
    if (width == 8u) {
        emulator->x86.gpr[XXEMUL_X86_RCX] = text;
        if (frame->extended) {
            emulator->x86.gpr[XXEMUL_X86_RDX] = params[1];
            emulator->x86.gpr[XXEMUL_X86_R8] = params[2];
        }
    } else if (frame->extended && (!win_store(process, frame->call_sp + 8u, 4u, params[1]) ||
                                   !win_store(process, frame->call_sp + 12u, 4u, params[2]))) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86.ip = frame->callback;
    return XXEMUL_STATUS_OK;
}

static int win_locale_enum_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    const int arm = emulator->arch == XXEMUL_ARCH_ARM;
    const uint64_t sp = arm ? emulator->arm.sp : emulator->x86.gpr[XXEMUL_X86_RSP];
    if (ip != process->runtime_base + WIN_LOCALE_ENUM_RETURN_OFFSET) {
        /* Discard an enumeration only if SEH already unwound past its caller. */
        while (thread->locale_enum_depth) {
            const win_locale_enum_frame *frame = &thread->locale_enums[thread->locale_enum_depth - 1u];
            if (sp < (arm ? frame->arm_caller.sp : frame->caller.gpr[XXEMUL_X86_RSP])) break;
            --thread->locale_enum_depth;
        }
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->locale_enum_depth) return 1;
    win_locale_enum_frame *frame = &thread->locale_enums[thread->locale_enum_depth - 1u];
    if (sp != frame->call_sp + (arm ? 0u : frame->extended && win_word_size(emulator) == 4u ? 16u : 8u)) return 1;
    const uint32_t next = (uint32_t)(arm ? emulator->arm.gpr[0] : emulator->x86.gpr[XXEMUL_X86_RAX]) ?
        win_locale_enum_next(process, frame) : 0u;
    if (arm) emulator->arm = frame->arm_caller;
    else {
        emulator->x86 = frame->caller;
        emulator->x87_control = frame->control;
        emulator->x86_mxcsr = frame->mxcsr;
    }
    if (next) *status = win_locale_enum_invoke(process, frame, next);
    else {
        /* A FALSE callback stops enumeration without making the API fail. */
        win_locale_enum_return(process, frame->return_ip, 1u, frame->extended);
        --thread->locale_enum_depth;
        *status = XXEMUL_STATUS_OK;
    }
    win_locale_enum_info(emulator, info, ip);
    return 1;
}

static int win_locale_enum_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                               xxemul_step_info *info, xxemul_status *status)
{
    const int extended = win_equal(api->name, "EnumSystemLocalesEx");
    const int wide = extended || win_equal(api->name, "EnumSystemLocalesW");
    if ((!win_equal(api->module, "kernel32.dll") && !win_equal(api->module, "kernelbase.dll") &&
         !win_equal(api->module, "api-ms-win-core-localization-l1-2-1.dll")) ||
        (!wide && !win_equal(api->name, "EnumSystemLocalesA"))) return 0;
    xxemul *emulator = process->emulator;
    const int arm = emulator->arch == XXEMUL_ARCH_ARM;
    const uint64_t ip = arm ? emulator->arm.pc : emulator->x86.ip;
    const uint32_t flags = (uint32_t)args[1];
    const uint8_t width = win_word_size(emulator);
    unsigned error = 0u;
    if (!args[0] || (extended && args[3])) error = 87u;
    else if (extended) {
        if (flags & ~0x3fu) error = 1004u;
    }
    else if ((flags & ~(uint32_t)(WIN_LCID_INSTALLED | WIN_LCID_SUPPORTED | WIN_LCID_ALTERNATE_SORTS)) ||
             (flags & (WIN_LCID_INSTALLED | WIN_LCID_SUPPORTED)) == (WIN_LCID_INSTALLED | WIN_LCID_SUPPORTED)) error = 1004u;
    if (error) {
        process->last_error = error;
        if (!win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, error)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        win_locale_enum_return(process, return_ip, 0u, extended);
        win_locale_enum_info(emulator, info, ip);
        *status = XXEMUL_STATUS_OK;
        return 1;
    }

    win_thread_context *thread = &process->threads[process->thread_current];
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (thread->locale_enum_depth == WIN_LOCALE_ENUM_DEPTH) return 1;
    win_locale_enum_frame *frame = &thread->locale_enums[thread->locale_enum_depth];
    frame->cursor = 0u;
    frame->flags = (uint8_t)flags;
    frame->wide = (uint8_t)wide;
    frame->extended = (uint8_t)extended;
    frame->parameter = extended ? args[2] : 0u;
    const uint32_t first = win_locale_enum_next(process, frame);
    if (!first) {
        win_locale_enum_return(process, return_ip, 1u, extended);
        *status = XXEMUL_STATUS_OK;
    } else {
        const uint64_t top = arm ? emulator->arm.sp : emulator->x86.gpr[XXEMUL_X86_RSP];
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (top < 80u) return 1;
        frame->callback = args[0];
        frame->return_ip = return_ip;
        frame->call_sp = (top & ~UINT64_C(15)) - (!arm && width == 8u ? 72u : extended ? 48u : 32u);
        if (arm) frame->arm_caller = emulator->arm;
        else {
            frame->caller = emulator->x86;
            frame->control = emulator->x87_control;
            frame->mxcsr = emulator->x86_mxcsr;
        }
        *status = win_locale_enum_invoke(process, frame, first);
        if (*status == XXEMUL_STATUS_OK) ++thread->locale_enum_depth;
    }
    win_locale_enum_info(emulator, info, ip);
    return 1;
}
