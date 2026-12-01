/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_HOST_PATH_H
#define XXEMUL_HOST_PATH_H

#include <stddef.h>
#include <stdint.h>

/* Shared host path confinement: canonical root; reject symlinks/reparse points
 * and parent traversal, resolve existing components case-insensitively. */
int xxemul_host_root_path(char *root, size_t capacity, const char *workdir);
uint16_t xxemul_host_resolve(const char *root, const char *guest, char *host, size_t capacity, int creating);

int xxemul_host_path_kind(const char *path);

#endif
