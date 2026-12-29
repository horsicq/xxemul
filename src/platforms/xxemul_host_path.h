/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_HOST_PATH_H
#define XXEMUL_HOST_PATH_H

#include <stddef.h>
#include <stdint.h>
#if defined(_WIN32)
#include <wchar.h>
/* Return buffer or an allocated path; the caller frees an allocated result. */
wchar_t *xxemul_host_native_path(const char *path, wchar_t *buffer, size_t capacity);
#endif

struct xx_io_device;

/* Canonical root, UTF-8 on Windows (UTF-8 input, with legacy ANSI fallback). */
int xxemul_host_root_path(char *root, size_t capacity, const char *workdir);
/* Only for the Windows guest, whose host filesystem calls still use ANSI APIs:
 * return a canonical root as lossless ANSI bytes, or fail if unrepresentable. */
int xxemul_host_dos_root_path(char *root, size_t capacity, const char *workdir);
/* Upgrade a bounded state-file host path from legacy ANSI to UTF-8 on Windows.
 * Terminates the field first. Valid UTF-8 stays unchanged; fails when it would not fit. */
int xxemul_host_path_upgrade(char *path, size_t capacity);
/* Return the relative suffix inside root (skip separators), or NULL outside.
 * Windows compares UTF-8 host paths with Unicode case-insensitive rules. */
const char *xxemul_host_path_relative(const char *root, const char *path);
/* Convert a host filename to lossless ANSI bytes for a Windows-hosted guest. */
int xxemul_host_dos_filename(char *target, size_t capacity, const char *name);
#define XXEMUL_HOST_RESOLVE_ENTRY 4
/* Confine paths, rejecting parent traversal and symlinks/reparse points.
 * Guest components are UTF-8 on Windows, with ANSI fallback for invalid UTF-8. */
uint16_t xxemul_host_resolve(const char *root, const char *guest, char *host, size_t capacity, int creating);
/* As above, but decode DOS/Win16/Atari guest components strictly as ANSI. */
uint16_t xxemul_host_resolve_dos(const char *root, const char *guest, char *host, size_t capacity, int creating);
/* Convert an 8.3 name, or a DOS wildcard, to the padded FCB fields. */
int xxemul_host_dos_short_pattern(const char *name, uint8_t fields[11], int pattern);

int xxemul_host_path_kind(const char *path);
/* Every entry of a folder except ".", ".." and links, in name order; UTF-8 names. */
int xxemul_host_directory_list(const char *path, void (*entry)(void *context, const char *name, int directory), void *context);

/* Use the resolver's UTF-8 encoding on Windows, native bytes elsewhere. */
struct xx_io_device *xxemul_host_file_open(const char *path, const char *mode);
int xxemul_host_file_remove(const char *path);
int xxemul_host_directory_create(const char *path);
int xxemul_host_directory_remove(const char *path);
int xxemul_host_file_rename(const char *source, const char *destination);
int xxemul_host_file_replace(const char *source, const char *destination, int overwrite);
int xxemul_host_file_dos_attributes(const char *path, uint16_t *attributes, int set);
/* The time of the last change of a file or folder, in nanoseconds since 1970. 0 on failure. */
int xxemul_host_file_modified(const char *path, uint64_t *nanoseconds, int set);
/* Set creation time in Unix seconds where the host filesystem supports it. */
int xxemul_host_file_set_creation_time(const char *path, int64_t seconds);
/* Model DOS allocation units as 4 KiB clusters. */
int xxemul_host_dos_drive_space(const char *root, uint16_t *available, uint16_t *total);

/* Host folders mounted at guest names that are not drive letters: a Unix path
 * prefix ("/mnt/d") or an AmigaDOS volume ("DH1:"). */
#define XXEMUL_HOST_MOUNT_LIMIT 26u
typedef struct xxemul_host_mounts {
    struct {
        char name[32];
        char *root; /* UTF-8 on Windows, native bytes elsewhere; owned */
    } items[XXEMUL_HOST_MOUNT_LIMIT];
    size_t count;
} xxemul_host_mounts;

/* directory is a UTF-8 (or native) path of an existing folder. 0 on failure. */
int xxemul_host_mounts_add(xxemul_host_mounts *mounts, const char *name, const char *directory);
int xxemul_host_mounts_copy(xxemul_host_mounts *target, const xxemul_host_mounts *source);
void xxemul_host_mounts_free(xxemul_host_mounts *mounts);
/* The root of the mount that holds the Unix path guest, or NULL. *relative is
 * then the rest of the path, without a leading separator. */
const char *xxemul_host_mounts_unix(const xxemul_host_mounts *mounts, const char *guest, const char **relative);
/* As above for "VOLUME:rest"; the volume name is case-insensitive. */
const char *xxemul_host_mounts_volume(const xxemul_host_mounts *mounts, const char *guest, const char **relative);

/* A clock of the host that only goes on, and a short rest for one that has nothing to do. */
uint64_t xxemul_host_milliseconds(void);
void xxemul_host_pause(unsigned milliseconds);

#endif
