/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_HOST_PATH_H
#define XXEMUL_HOST_PATH_H

#include <stddef.h>
#include <stdint.h>

struct xx_io_device;

/* Shared host path confinement: canonical root; reject symlinks/reparse points
 * and parent traversal, resolve existing components case-insensitively. */
int xxemul_host_root_path(char *root, size_t capacity, const char *workdir);
/* Windows DOS front ends also accept UTF-8 host paths. Return native bytes. */
int xxemul_host_dos_root_path(char *root, size_t capacity, const char *workdir);
int xxemul_host_dos_filename(char *target, size_t capacity, const char *name);
#define XXEMUL_HOST_RESOLVE_ENTRY 4
uint16_t xxemul_host_resolve(const char *root, const char *guest, char *host, size_t capacity, int creating);
/* Convert an 8.3 name, or a DOS wildcard, to the padded FCB fields. */
int xxemul_host_dos_short_pattern(const char *name, uint8_t fields[11], int pattern);

int xxemul_host_path_kind(const char *path);
/* Every entry of a folder except ".", ".." and links, in name order; UTF-8 names. */
int xxemul_host_directory_list(const char *path, void (*entry)(void *context, const char *name, int directory), void *context);

/* Use the resolver's native filename encoding for operations on resolved paths. */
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
        char *root; /* native bytes; owned */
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
