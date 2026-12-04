/* SPDX-License-Identifier: MIT */

_Static_assert(WIN_ERROR_INFO_THUNK_OFFSET + 2u * sizeof(win_error_info_abi) * WIN_THUNK_STRIDE <= WIN_LOCALE_ENUM_RETURN_OFFSET &&
                   WIN_LOCALE_ENUM_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET,
               "Locale enumeration callback return must have a private runtime slot");

static void win_locale_enum_return(xxemul_windows *process, uint64_t return_ip, unsigned value, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = return_ip;
        info->size = 1u;
    }
    cpu->gpr[XXEMUL_X86_RAX] = value;
    cpu->gpr[XXEMUL_X86_RSP] += win_word_size(process->emulator) == 8u ? 8u : 12u;
    cpu->ip = return_ip;
}

static int win_locale_enum_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    if (ip != process->runtime_base + WIN_LOCALE_ENUM_RETURN_OFFSET) {
        /* Discard an enumeration only if SEH already unwound past its caller. */
        while (thread->locale_enum_depth &&
               emulator->x86.gpr[XXEMUL_X86_RSP] >= thread->locale_enums[thread->locale_enum_depth - 1u].caller.gpr[XXEMUL_X86_RSP])
            --thread->locale_enum_depth;
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->locale_enum_depth) return 1;
    win_locale_enum_frame *frame = &thread->locale_enums[thread->locale_enum_depth - 1u];
    if (emulator->x86.gpr[XXEMUL_X86_RSP] != frame->call_sp + 8u) return 1;
    emulator->x86 = frame->caller;
    emulator->x87_control = frame->control;
    emulator->x86_mxcsr = frame->mxcsr;
    /* A FALSE callback stops enumeration without making the API fail.
     * The modeled installation has one enumerable locale, en-US. */
    win_locale_enum_return(process, frame->return_ip, 1u, info);
    --thread->locale_enum_depth;
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static int win_locale_enum_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                               xxemul_step_info *info, xxemul_status *status)
{
    enum { INSTALLED = 1u, SUPPORTED = 2u, ALTERNATE_SORTS = 4u };
    if (!win_equal(api->module, "kernel32.dll") || !win_equal(api->name, "EnumSystemLocalesW")) return 0;
    const uint32_t flags = (uint32_t)args[1];
    const uint8_t width = win_word_size(process->emulator);
    unsigned error = 0u;
    if (!args[0]) error = 87u;
    else if ((flags & ~(uint32_t)(INSTALLED | SUPPORTED | ALTERNATE_SORTS)) ||
             (flags & (INSTALLED | SUPPORTED)) == (INSTALLED | SUPPORTED)) error = 1004u;
    *status = XXEMUL_STATUS_OK;
    if (error || flags == ALTERNATE_SORTS) {
        if (error) {
            process->last_error = error;
            if (!win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, error)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        win_locale_enum_return(process, return_ip, error == 0u, info);
        return 1;
    }

    win_thread_context *thread = &process->threads[process->thread_current];
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (thread->locale_enum_depth == WIN_LOCALE_ENUM_DEPTH) return 1;
    xxemul *emulator = process->emulator;
    const uint64_t top = emulator->x86.gpr[XXEMUL_X86_RSP];
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (top < 80u || !xxemul_windows_memory_access(process, args[0], 1u, 8u, 1)) return 1;
    const uint64_t call_sp = (top & ~UINT64_C(15)) - (width == 8u ? 72u : 32u);
    const uint64_t text = call_sp + (width == 8u ? 48u : 8u);
    const uint64_t sentinel = process->runtime_base + WIN_LOCALE_ENUM_RETURN_OFFSET;
    char lcid[9];
    (void)snprintf(lcid, sizeof(lcid), "%08lx", (unsigned long)WIN_DEFAULT_LANGID);
    if (!win_write_wide(process, text, lcid, sizeof(lcid)) || !win_store(process, call_sp, width, sentinel) ||
        (width == 4u && !win_store(process, call_sp + 4u, width, text))) return 1;
    win_locale_enum_frame *frame = &thread->locale_enums[thread->locale_enum_depth++];
    *frame = (win_locale_enum_frame){.caller = emulator->x86, .return_ip = return_ip, .call_sp = call_sp,
        .control = emulator->x87_control, .mxcsr = emulator->x86_mxcsr};
    emulator->x86.gpr[XXEMUL_X86_RSP] = call_sp;
    if (width == 8u) emulator->x86.gpr[XXEMUL_X86_RCX] = text;
    emulator->x86.ip = args[0];
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = frame->caller.ip;
        info->next_address = args[0];
        info->size = 1u;
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}
