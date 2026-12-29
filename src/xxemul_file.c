/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include <xxemul/xxemul_file.h>

#if defined(_WIN32)
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#endif

FILE *xxemul_fopen_utf8(const char *path, const char *mode)
{
#if defined(_WIN32)
    wchar_t *wide, *wide_mode;
    FILE *file;
    int count, error;
    size_t mode_length;
    if (!path || !mode) { errno = EINVAL; return NULL; }
    count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!count) { errno = EINVAL; return NULL; }
    mode_length = strlen(mode);
    if (mode_length >= SIZE_MAX / sizeof(*wide) - (size_t)count) { errno = ENOMEM; return NULL; }
    wide = malloc(((size_t)count + mode_length + 1u) * sizeof(*wide));
    if (!wide) { errno = ENOMEM; return NULL; }
    wide_mode = wide + count;
    for (size_t i = 0u; i <= mode_length; ++i) wide_mode[i] = (wchar_t)(unsigned char)mode[i];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, count)) {
        free(wide);
        errno = EINVAL;
        return NULL;
    }
    file = _wfopen(wide, wide_mode);
    error = errno;
    free(wide);
    errno = error;
    return file;
#else
    return fopen(path, mode);
#endif
}
