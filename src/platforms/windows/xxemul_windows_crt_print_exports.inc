/* SPDX-License-Identifier: MIT */

enum {
    WIN_PRINT_VA = 1u, WIN_PRINT_WIDE = 2u, WIN_PRINT_SIZE = 4u,
    WIN_PRINT_SECURE = 8u, WIN_PRINT_LIMIT = 16u, WIN_PRINT_LOCALE = 32u,
    WIN_PRINT_COUNT = 64u, WIN_PRINT_TERMINATE = 128u,
    WIN_PRINT_STREAM = 256u, WIN_PRINT_STDOUT = 512u
};

static const struct win_print_export {
    const char *name;
    unsigned flags;
} win_print_exports[] = {
    {"_snprintf", WIN_PRINT_SIZE},
    {"_snwprintf", WIN_PRINT_SIZE | WIN_PRINT_WIDE},
    {"_vsnprintf", WIN_PRINT_SIZE | WIN_PRINT_VA},
    {"_vsnwprintf", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA},
    {"_snprintf_s", WIN_PRINT_SIZE | WIN_PRINT_SECURE | WIN_PRINT_LIMIT},
    {"_snwprintf_s", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_SECURE | WIN_PRINT_LIMIT},
    {"_vsnprintf_s", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LIMIT},
    {"_vsnwprintf_s", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LIMIT},
    {"sprintf_s", WIN_PRINT_SIZE | WIN_PRINT_SECURE},
    {"swprintf_s", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_SECURE},
    {"vsprintf_s", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_SECURE},
    {"vswprintf_s", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE},
    {"_scprintf", WIN_PRINT_COUNT},
    {"_scwprintf", WIN_PRINT_COUNT | WIN_PRINT_WIDE},
    {"_vscprintf", WIN_PRINT_COUNT | WIN_PRINT_VA},
    {"_vscwprintf", WIN_PRINT_COUNT | WIN_PRINT_WIDE | WIN_PRINT_VA},
    {"vsnprintf", WIN_PRINT_SIZE | WIN_PRINT_VA},
    {"vswprintf", WIN_PRINT_WIDE | WIN_PRINT_VA},
    {"_swprintf", WIN_PRINT_WIDE},
    {"_vswprintf", WIN_PRINT_WIDE | WIN_PRINT_VA},
    {"_swprintf_c", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_TERMINATE},
    {"_vswprintf_c", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_TERMINATE},
    {"_snprintf_c", WIN_PRINT_SIZE | WIN_PRINT_TERMINATE},
    {"_vsnprintf_c", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_TERMINATE},
    {"_sprintf_l", WIN_PRINT_LOCALE},
    {"_vsprintf_l", WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"__swprintf_l", WIN_PRINT_WIDE | WIN_PRINT_LOCALE},
    {"_vswprintf_l", WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"__vswprintf_l", WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_snprintf_l", WIN_PRINT_SIZE | WIN_PRINT_LOCALE},
    {"_snwprintf_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_LOCALE},
    {"_vsnprintf_l", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_vsnwprintf_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_snprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_SECURE | WIN_PRINT_LIMIT | WIN_PRINT_LOCALE},
    {"_snwprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_SECURE | WIN_PRINT_LIMIT | WIN_PRINT_LOCALE},
    {"_vsnprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LIMIT | WIN_PRINT_LOCALE},
    {"_vsnwprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LIMIT | WIN_PRINT_LOCALE},
    {"_sprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_swprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_vsprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_vswprintf_s_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_swprintf_c_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_TERMINATE | WIN_PRINT_LOCALE},
    {"_vswprintf_c_l", WIN_PRINT_SIZE | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_TERMINATE | WIN_PRINT_LOCALE},
    {"_snprintf_c_l", WIN_PRINT_SIZE | WIN_PRINT_TERMINATE | WIN_PRINT_LOCALE},
    {"_vsnprintf_c_l", WIN_PRINT_SIZE | WIN_PRINT_VA | WIN_PRINT_TERMINATE | WIN_PRINT_LOCALE},
    {"_scprintf_l", WIN_PRINT_COUNT | WIN_PRINT_LOCALE},
    {"_scwprintf_l", WIN_PRINT_COUNT | WIN_PRINT_WIDE | WIN_PRINT_LOCALE},
    {"_vscprintf_l", WIN_PRINT_COUNT | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_vscwprintf_l", WIN_PRINT_COUNT | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"printf_s", WIN_PRINT_STDOUT | WIN_PRINT_SECURE},
    {"wprintf", WIN_PRINT_STDOUT | WIN_PRINT_WIDE},
    {"wprintf_s", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_SECURE},
    {"vprintf", WIN_PRINT_STDOUT | WIN_PRINT_VA},
    {"vwprintf", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_VA},
    {"vprintf_s", WIN_PRINT_STDOUT | WIN_PRINT_VA | WIN_PRINT_SECURE},
    {"vwprintf_s", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE},
    {"fprintf_s", WIN_PRINT_STREAM | WIN_PRINT_SECURE},
    {"fwprintf", WIN_PRINT_STREAM | WIN_PRINT_WIDE},
    {"fwprintf_s", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_SECURE},
    {"vfprintf_s", WIN_PRINT_STREAM | WIN_PRINT_VA | WIN_PRINT_SECURE},
    {"vfwprintf", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_VA},
    {"vfwprintf_s", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE},
    {"_printf_l", WIN_PRINT_STDOUT | WIN_PRINT_LOCALE},
    {"_wprintf_l", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_LOCALE},
    {"_printf_s_l", WIN_PRINT_STDOUT | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_wprintf_s_l", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_vprintf_l", WIN_PRINT_STDOUT | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_vwprintf_l", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_vprintf_s_l", WIN_PRINT_STDOUT | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_vwprintf_s_l", WIN_PRINT_STDOUT | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_fprintf_l", WIN_PRINT_STREAM | WIN_PRINT_LOCALE},
    {"_fwprintf_l", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_LOCALE},
    {"_fprintf_s_l", WIN_PRINT_STREAM | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_fwprintf_s_l", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_vfprintf_l", WIN_PRINT_STREAM | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_vfwprintf_l", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_LOCALE},
    {"_vfprintf_s_l", WIN_PRINT_STREAM | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
    {"_vfwprintf_s_l", WIN_PRINT_STREAM | WIN_PRINT_WIDE | WIN_PRINT_VA | WIN_PRINT_SECURE | WIN_PRINT_LOCALE},
};

static unsigned win_print_format_index(unsigned flags)
{
    return (unsigned)((flags & (WIN_PRINT_COUNT | WIN_PRINT_STDOUT)) == 0u) +
           (unsigned)((flags & WIN_PRINT_SIZE) != 0u) + (unsigned)((flags & WIN_PRINT_LIMIT) != 0u);
}

static const struct win_print_export *win_print_export_of(const char *name)
{
    for (size_t i = 0u; i < sizeof(win_print_exports) / sizeof(*win_print_exports); ++i)
        if (strcmp(name, win_print_exports[i].name) == 0) return &win_print_exports[i];
    return NULL;
}
