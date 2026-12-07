/* SPDX-License-Identifier: MIT */

_Static_assert(WIN_FONT_ENUM_RETURN_OFFSET == WIN_FDI_RETURN_OFFSET + WIN_THUNK_STRIDE &&
                   WIN_FONT_ENUM_RETURN_OFFSET + WIN_THUNK_STRIDE == WIN_CBT_RETURN_OFFSET,
               "Font enumeration callback must have a private runtime return slot");

static void win_font_enum_return(xxemul_windows *process, uint64_t return_ip, uint32_t value, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = return_ip;
        info->size = 1u;
    }
    cpu->gpr[XXEMUL_X86_RAX] = value;
    cpu->gpr[XXEMUL_X86_RSP] += win_word_size(process->emulator) == 8u ? 8u : 20u;
    cpu->ip = return_ip;
}

static int win_font_enum_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    if (ip != process->runtime_base + WIN_FONT_ENUM_RETURN_OFFSET) {
        /* Discard callbacks if SEH unwinds past their API frame. */
        while (thread->font_enum_depth &&
               sp >= thread->font_enums[thread->font_enum_depth - 1u].caller.gpr[XXEMUL_X86_RSP])
            --thread->font_enum_depth;
        return 0;
    }

    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->font_enum_depth) return 1;
    const win_font_enum_frame *frame = &thread->font_enums[thread->font_enum_depth - 1u];
    if (sp != frame->call_sp + (win_word_size(emulator) == 8u ? 8u : 20u)) return 1;
    const uint32_t result = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    emulator->x86 = frame->caller;
    emulator->x87_control = frame->control;
    emulator->x86_mxcsr = frame->mxcsr;
    win_font_enum_return(process, frame->return_ip, result, info);
    --thread->font_enum_depth;
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static int win_font_enum_records(xxemul_windows *process, uint64_t logfont, uint64_t metrics, int wide)
{
    uint8_t font[284] = {0}; /* ENUMLOGFONTW, or its shorter ANSI layout. */
    uint8_t text_metrics[60] = {0};
    static const char style[] = "Regular";
    const size_t unit = wide ? 2u : 1u, full_name = 28u + 32u * unit;
    const size_t style_name = full_name + 64u * unit;
    if (!win_gdi_build_text_metrics(NULL, wide, text_metrics)) return 0;
    win_put32(font, win_le32(text_metrics)); /* lfHeight */
    win_put32(font + 4u, win_le32(text_metrics + 20u)); /* lfWidth */
    win_put32(font + 16u, win_le32(text_metrics + 28u)); /* lfWeight */
    font[23u] = 1u; /* DEFAULT_CHARSET */
    for (size_t i = 0u; i < sizeof(win_gdi_system_face) / sizeof(*win_gdi_system_face); ++i) {
        font[28u + i * unit] = (uint8_t)win_gdi_system_face[i];
        font[full_name + i * unit] = (uint8_t)win_gdi_system_face[i];
    }
    for (size_t i = 0u; i < sizeof(style); ++i) font[style_name + i * unit] = (uint8_t)style[i];
    return win_write(process, logfont, font, style_name + 32u * unit) &&
           win_write(process, metrics, text_metrics, wide ? sizeof(text_metrics) : 56u);
}

static int win_font_enum_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                            xxemul_step_info *info, xxemul_status *status)
{
    if (!win_equal(api->module, "gdi32.dll") ||
        (!win_equal(api->name, "EnumFontFamiliesA") && !win_equal(api->name, "EnumFontFamiliesW") &&
         !win_equal(api->name, "EnumFontsA") && !win_equal(api->name, "EnumFontsW"))) return 0;

    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const win_gui_object *dc = win_gui_at(process, args[0]);
    const uint8_t width = win_word_size(emulator);
    const int wide = win_suffix(api->name, "W");
    uint16_t face[256];
    uint32_t error = 0u;
    if (!dc || dc->kind != WIN_GUI_DC) error = 6u;
    else if (!args[2]) error = 87u;
    else if (win_gui_read_text_value(process, args[1], wide, 32u, face) != XXEMUL_STATUS_OK) error = 998u;
    else if (thread->font_enum_depth == WIN_FONT_ENUM_DEPTH) error = 8u;
    if (error || (face[0] && !win_reg_name_equal(face, win_gdi_system_face))) {
        *status = XXEMUL_STATUS_OK;
        if (error) {
            process->last_error = error;
            if (!win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, error)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        win_font_enum_return(process, return_ip, 0u, info);
        return 1;
    }

    /* The portable renderer exposes one raster family. Both APIs enumerate
     * that family or its one modeled size when the caller names it. */
    const uint64_t top = emulator->x86.gpr[XXEMUL_X86_RSP];
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (top < 528u || !xxemul_windows_memory_access(process, args[2], 1u, 8u, 1)) return 1;
    const uint64_t call_sp = (top & ~UINT64_C(15)) - (width == 8u ? 520u : 512u);
    const uint64_t logfont = call_sp + 48u, metrics = logfont + 284u;
    const uint64_t sentinel = process->runtime_base + WIN_FONT_ENUM_RETURN_OFFSET;
    const uint64_t raster_font_type = 1u; /* RASTER_FONTTYPE */
    if (!win_font_enum_records(process, logfont, metrics, wide) || !win_store(process, call_sp, width, sentinel)) return 1;
    if (width == 4u) {
        if (!win_store(process, call_sp + 4u, 4u, logfont) || !win_store(process, call_sp + 8u, 4u, metrics) ||
            !win_store(process, call_sp + 12u, 4u, raster_font_type) || !win_store(process, call_sp + 16u, 4u, args[3])) return 1;
    }
    win_font_enum_frame *frame = &thread->font_enums[thread->font_enum_depth++];
    *frame = (win_font_enum_frame){.caller = emulator->x86, .return_ip = return_ip, .call_sp = call_sp,
        .control = emulator->x87_control, .mxcsr = emulator->x86_mxcsr};
    emulator->x86.gpr[XXEMUL_X86_RSP] = call_sp;
    if (width == 8u) {
        emulator->x86.gpr[XXEMUL_X86_RCX] = logfont;
        emulator->x86.gpr[XXEMUL_X86_RDX] = metrics;
        emulator->x86.gpr[XXEMUL_X86_R8] = raster_font_type;
        emulator->x86.gpr[XXEMUL_X86_R9] = args[3];
    }
    emulator->x86.ip = args[2];
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = frame->caller.ip;
        info->next_address = args[2];
        info->size = 1u;
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}
