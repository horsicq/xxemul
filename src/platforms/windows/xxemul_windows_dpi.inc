/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* DPI awareness. The guest display always has 96 DPI, so a context changes
 * only what these functions report. The manifest of the program is not read.
 * Contexts are kept as 1 to 5, in the order of the pseudo handles -1 to -5;
 * 0 means the default of the thread or the process. */
#define WIN_DPI 96u
#define WIN_DPI_THREAD_DEFAULT UINT32_C(0x80000000)
static const uint32_t win_dpi_contexts[] = {0x6010u, 0x6011u, 0x12u, 0x22u, 0x40006010u};

static uint8_t win_dpi_current(const xxemul_windows *p)
{
    const uint8_t thread = p->threads[p->thread_current].dpi_context;
    return thread ? thread : p->dpi_context ? p->dpi_context : 1u;
}

static uint8_t win_dpi_context(uint64_t context)
{
    const int32_t pseudo = (int32_t)(uint32_t)context;
    if (pseudo < 0 && pseudo >= -5) return (uint8_t)-pseudo;
    for (size_t i = 0u; i < sizeof(win_dpi_contexts) / sizeof(win_dpi_contexts[0]); ++i)
        if (((uint32_t)context & ~WIN_DPI_THREAD_DEFAULT) == win_dpi_contexts[i]) return (uint8_t)(i + 1u);
    return 0u;
}

/* Returns 1 when the call is done. The ForDpi functions continue under the
 * name of the plain function. */
static int win_dpi_call(xxemul_windows *p, const char **name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    const uint8_t context = win_dpi_context(arg[0]);
    static const struct { const char *name, *plain; uint8_t dpi; } scaled[] = {
        {"GetSystemMetricsForDpi", "GetSystemMetrics", 1u},
        {"AdjustWindowRectExForDpi", "AdjustWindowRectEx", 4u},
        {"SystemParametersInfoForDpi", "SystemParametersInfoW", 4u},
    };
    *status = XXEMUL_STATUS_OK;
    for (size_t i = 0u; i < sizeof(scaled) / sizeof(scaled[0]); ++i) {
        if (!win_equal(*name, scaled[i].name)) continue;
        if ((uint32_t)arg[scaled[i].dpi] == WIN_DPI) {
            *name = scaled[i].plain;
            return 0;
        }
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    *result = 0u;
    if (win_equal(*name, "GetThreadDpiAwarenessContext")) *result = win_dpi_contexts[win_dpi_current(p) - 1u];
    else if (win_equal(*name, "SetThreadDpiAwarenessContext")) {
        win_thread_context *thread = &p->threads[p->thread_current];
        if (!context) p->last_error = 87u;
        else {
            *result = win_dpi_contexts[win_dpi_current(p) - 1u] | (thread->dpi_context ? 0u : WIN_DPI_THREAD_DEFAULT);
            thread->dpi_context = (int32_t)(uint32_t)arg[0] < -5 ? 0u : context;
        }
    } else if (win_equal(*name, "GetWindowDpiAwarenessContext") || win_equal(*name, "GetDpiForWindow")) {
        const win_gui_object *window = win_gui_at(p, arg[0]);
        if (!window) p->last_error = 1400u;
        else if (win_equal(*name, "GetDpiForWindow")) *result = WIN_DPI;
        else *result = win_dpi_contexts[(window->dpi_context ? window->dpi_context : 1u) - 1u];
    } else if (win_equal(*name, "GetAwarenessFromDpiAwarenessContext")) *result = !context ? UINT32_MAX : context == 5u ? 0u : context > 2u ? 2u : context - 1u;
    else if (win_equal(*name, "GetDpiFromDpiAwarenessContext")) *result = context && context != 3u && context != 4u ? WIN_DPI : 0u;
    else if (win_equal(*name, "IsValidDpiAwarenessContext")) *result = context != 0u;
    else if (win_equal(*name, "AreDpiAwarenessContextsEqual")) *result = context && context == win_dpi_context(arg[1]);
    else if (win_equal(*name, "GetDpiForSystem")) *result = WIN_DPI;
    else if (win_equal(*name, "IsProcessDPIAware")) *result = win_dpi_current(p) != 1u && win_dpi_current(p) != 5u;
    else if (win_equal(*name, "SetProcessDPIAware")) {
        if (!p->dpi_context) p->dpi_context = 2u;
        *result = 1u;
    } else if (win_equal(*name, "SetProcessDpiAwarenessContext")) {
        if (!context) p->last_error = 87u;
        else if (p->dpi_context) p->last_error = 5u;
        else {
            p->dpi_context = context;
            *result = 1u;
        }
    } else return 0;
    return 1;
}
