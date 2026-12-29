/* SPDX-License-Identifier: MIT */

enum win_secure_kind {
    WIN_SEC_COPY, WIN_SEC_CAT, WIN_SEC_NCOPY, WIN_SEC_NCAT, WIN_SEC_TOKEN,
    WIN_SEC_LOWER, WIN_SEC_UPPER, WIN_SEC_SET, WIN_SEC_NSET,
    WIN_SEC_TOA, WIN_SEC_UTOA, WIN_SEC_TOA64, WIN_SEC_UTOA64,
    WIN_SEC_MOVE, WIN_SEC_WMEMCOPY, WIN_SEC_MAKEPATH, WIN_SEC_SPLITPATH,
    WIN_SEC_GMT32, WIN_SEC_GMT64, WIN_SEC_LOCAL32, WIN_SEC_LOCAL64,
    WIN_SEC_ASCTIME, WIN_SEC_CTIME32, WIN_SEC_CTIME64
};

static const struct win_secure_export {
    const char *name;
    uint8_t kind, unit, words;
} win_secure_exports[] = {
    {"strcpy_s", WIN_SEC_COPY, 1u, 3u},
    {"wcscpy_s", WIN_SEC_COPY, 2u, 3u},
    {"_mbscpy_s", WIN_SEC_COPY, 1u, 3u},
    {"_mbscpy_s_l", WIN_SEC_COPY, 1u, 4u},
    {"strcat_s", WIN_SEC_CAT, 1u, 3u},
    {"wcscat_s", WIN_SEC_CAT, 2u, 3u},
    {"_mbscat_s", WIN_SEC_CAT, 1u, 3u},
    {"_mbscat_s_l", WIN_SEC_CAT, 1u, 4u},
    {"strncpy_s", WIN_SEC_NCOPY, 1u, 4u},
    {"wcsncpy_s", WIN_SEC_NCOPY, 2u, 4u},
    {"_mbsnbcpy_s", WIN_SEC_NCOPY, 1u, 4u},
    {"_mbsnbcpy_s_l", WIN_SEC_NCOPY, 1u, 5u},
    {"_mbsncpy_s", WIN_SEC_NCOPY, 1u, 4u},
    {"_mbsncpy_s_l", WIN_SEC_NCOPY, 1u, 5u},
    {"strncat_s", WIN_SEC_NCAT, 1u, 4u},
    {"wcsncat_s", WIN_SEC_NCAT, 2u, 4u},
    {"_mbsnbcat_s", WIN_SEC_NCAT, 1u, 4u},
    {"_mbsnbcat_s_l", WIN_SEC_NCAT, 1u, 5u},
    {"_mbsncat_s", WIN_SEC_NCAT, 1u, 4u},
    {"_mbsncat_s_l", WIN_SEC_NCAT, 1u, 5u},
    {"strtok_s", WIN_SEC_TOKEN, 1u, 3u},
    {"wcstok_s", WIN_SEC_TOKEN, 2u, 3u},
    {"_mbstok_s", WIN_SEC_TOKEN, 1u, 3u},
    {"_mbstok_s_l", WIN_SEC_TOKEN, 1u, 4u},
    {"_strlwr_s", WIN_SEC_LOWER, 1u, 2u},
    {"_wcslwr_s", WIN_SEC_LOWER, 2u, 2u},
    {"_mbslwr_s", WIN_SEC_LOWER, 1u, 2u},
    {"_strlwr_s_l", WIN_SEC_LOWER, 1u, 3u},
    {"_wcslwr_s_l", WIN_SEC_LOWER, 2u, 3u},
    {"_mbslwr_s_l", WIN_SEC_LOWER, 1u, 3u},
    {"_strupr_s", WIN_SEC_UPPER, 1u, 2u},
    {"_wcsupr_s", WIN_SEC_UPPER, 2u, 2u},
    {"_mbsupr_s", WIN_SEC_UPPER, 1u, 2u},
    {"_strupr_s_l", WIN_SEC_UPPER, 1u, 3u},
    {"_wcsupr_s_l", WIN_SEC_UPPER, 2u, 3u},
    {"_mbsupr_s_l", WIN_SEC_UPPER, 1u, 3u},
    {"_strset_s", WIN_SEC_SET, 1u, 3u},
    {"_wcsset_s", WIN_SEC_SET, 2u, 3u},
    {"_strnset_s", WIN_SEC_NSET, 1u, 4u},
    {"_wcsnset_s", WIN_SEC_NSET, 2u, 4u},
    {"_itoa_s", WIN_SEC_TOA, 1u, 4u},
    {"_ltoa_s", WIN_SEC_TOA, 1u, 4u},
    {"_ultoa_s", WIN_SEC_UTOA, 1u, 4u},
    {"_i64toa_s", WIN_SEC_TOA64, 1u, 4u},
    {"_ui64toa_s", WIN_SEC_UTOA64, 1u, 4u},
    {"_itow_s", WIN_SEC_TOA, 2u, 4u},
    {"_ltow_s", WIN_SEC_TOA, 2u, 4u},
    {"_ultow_s", WIN_SEC_UTOA, 2u, 4u},
    {"_i64tow_s", WIN_SEC_TOA64, 2u, 4u},
    {"_ui64tow_s", WIN_SEC_UTOA64, 2u, 4u},
    {"memmove_s", WIN_SEC_MOVE, 1u, 4u},
    {"wmemmove_s", WIN_SEC_MOVE, 2u, 4u},
    {"memcpy_s", WIN_SEC_WMEMCOPY, 1u, 4u},
    {"wmemcpy_s", WIN_SEC_WMEMCOPY, 2u, 4u},
    {"_makepath_s", WIN_SEC_MAKEPATH, 1u, 6u},
    {"_wmakepath_s", WIN_SEC_MAKEPATH, 2u, 6u},
    {"_splitpath_s", WIN_SEC_SPLITPATH, 1u, 9u},
    {"_wsplitpath_s", WIN_SEC_SPLITPATH, 2u, 9u},
    {"_gmtime32_s", WIN_SEC_GMT32, 1u, 2u},
    {"_gmtime64_s", WIN_SEC_GMT64, 1u, 2u},
    {"_localtime32_s", WIN_SEC_LOCAL32, 1u, 2u},
    {"_localtime64_s", WIN_SEC_LOCAL64, 1u, 2u},
    {"asctime_s", WIN_SEC_ASCTIME, 1u, 3u},
    {"_wasctime_s", WIN_SEC_ASCTIME, 2u, 3u},
    {"_ctime32_s", WIN_SEC_CTIME32, 1u, 3u},
    {"_ctime64_s", WIN_SEC_CTIME64, 1u, 3u},
    {"_wctime32_s", WIN_SEC_CTIME32, 2u, 3u},
    {"_wctime64_s", WIN_SEC_CTIME64, 2u, 3u},
};

static const struct win_secure_export *win_secure_export_of(const char *name)
{
    for (size_t i = 0u; i < sizeof(win_secure_exports) / sizeof(*win_secure_exports); ++i)
        if (strcmp(name, win_secure_exports[i].name) == 0) return &win_secure_exports[i];
    return NULL;
}
