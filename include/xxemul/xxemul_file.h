/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_FILE_H
#define XXEMUL_FILE_H

#include <xxemul/xxemul.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Open a host path encoded as UTF-8 on Windows, or as native bytes elsewhere. */
XXEMUL_API FILE *xxemul_fopen_utf8(const char *path, const char *mode);

#ifdef __cplusplus
}
#endif
#endif
