/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* A small FAT12/16/32 volume driver over an xx_io_device image, used to back a
 * DOS/Windows/Win16 drive letter with real file-level access (open, read, write,
 * seek, directory enumeration, create/delete/rename, attributes, free space).
 *
 * Paths are DOS-style, with '\' or '/' separators and no drive letter, e.g.
 * "SUB\\FILE.TXT" or "" / "\\" for the volume root. Short (8.3) names only on
 * lookup output; long-name directory entries are read through to their 8.3 alias
 * and skipped as standalone entries. All functions return a DOS error code
 * (0 on success; see XXEMUL_FAT_ERR_* below), so a DOS front end can pass it on
 * and the Windows/Win16 front ends can map it. */

#ifndef XXEMUL_FAT_H
#define XXEMUL_FAT_H

#include <stddef.h>
#include <stdint.h>

struct xx_io_device;

typedef struct xxemul_fat xxemul_fat;
typedef struct xxemul_fat_file xxemul_fat_file;
typedef struct xxemul_fat_dir xxemul_fat_dir;

/* DOS INT 21h error codes the driver returns. */
enum {
    XXEMUL_FAT_OK = 0,
    XXEMUL_FAT_ERR_FUNCTION = 1,      /* invalid function / unsupported volume */
    XXEMUL_FAT_ERR_FILE_NOT_FOUND = 2,
    XXEMUL_FAT_ERR_PATH_NOT_FOUND = 3,
    XXEMUL_FAT_ERR_TOO_MANY_OPEN = 4,
    XXEMUL_FAT_ERR_ACCESS_DENIED = 5,
    XXEMUL_FAT_ERR_INVALID_HANDLE = 6,
    XXEMUL_FAT_ERR_NO_MORE_FILES = 18,
    XXEMUL_FAT_ERR_WRITE_PROTECT = 19,
    XXEMUL_FAT_ERR_SECTOR_NOT_FOUND = 27,
    XXEMUL_FAT_ERR_DISK_FULL = 39,
    XXEMUL_FAT_ERR_FILE_EXISTS = 80
};

/* FAT directory attribute bits (DOS semantics). */
enum {
    XXEMUL_FAT_ATTR_READONLY = 0x01,
    XXEMUL_FAT_ATTR_HIDDEN = 0x02,
    XXEMUL_FAT_ATTR_SYSTEM = 0x04,
    XXEMUL_FAT_ATTR_VOLUME = 0x08,
    XXEMUL_FAT_ATTR_DIRECTORY = 0x10,
    XXEMUL_FAT_ATTR_ARCHIVE = 0x20
};

typedef struct {
    char name[13];          /* "NAME.EXT", uppercase, NUL-terminated */
    uint8_t attributes;     /* XXEMUL_FAT_ATTR_* */
    uint32_t size;          /* bytes; 0 for a directory */
    uint16_t dos_time;      /* packed DOS time (INT 21h/57h form) */
    uint16_t dos_date;      /* packed DOS date */
    uint32_t first_cluster; /* starting cluster, 0 if empty */
} xxemul_fat_entry;

typedef enum {
    XXEMUL_FAT_TYPE_UNKNOWN = 0,
    XXEMUL_FAT_TYPE_FAT12 = 12,
    XXEMUL_FAT_TYPE_FAT16 = 16,
    XXEMUL_FAT_TYPE_FAT32 = 32
} xxemul_fat_type;

/* Open a FAT volume over `image`. The volume takes ownership of `image` and closes
 * it in xxemul_fat_close. writable=0 refuses every mutating call with WRITE_PROTECT.
 * Returns NULL if the image has no recognizable FAT BPB. */
xxemul_fat *xxemul_fat_open(struct xx_io_device *image, int writable);
/* The same for a floppy of the Atari ST. Its TOS always takes one reserved sector
 * and two FATs, whatever the boot sector says. */
xxemul_fat *xxemul_fat_open_atari(struct xx_io_device *image, int writable);
void xxemul_fat_close(xxemul_fat *fat);
xxemul_fat_type xxemul_fat_volume_type(const xxemul_fat *fat);
int xxemul_fat_writable(const xxemul_fat *fat);
/* 11-byte space-padded OEM volume label (from the boot sector / root dir), or "" if none. */
void xxemul_fat_volume_label(const xxemul_fat *fat, char label[12]);

/* Metadata of one path. Returns 0 and fills `out`, or an error code. */
uint16_t xxemul_fat_stat(xxemul_fat *fat, const char *path, xxemul_fat_entry *out);

/* Free/total space in bytes and in the volume's own cluster/sector units. Any out pointer may be NULL. */
uint16_t xxemul_fat_space(xxemul_fat *fat, uint64_t *free_bytes, uint64_t *total_bytes,
                          uint32_t *bytes_per_cluster, uint32_t *free_clusters, uint32_t *total_clusters);

/* ---- file handles ---------------------------------------------------------
 * flags: bit0 read, bit1 write, bit2 create-if-missing, bit3 truncate,
 *        bit4 fail-if-exists (create-new). Opening "" or a directory fails. */
enum {
    XXEMUL_FAT_O_READ = 0x01,
    XXEMUL_FAT_O_WRITE = 0x02,
    XXEMUL_FAT_O_CREATE = 0x04,
    XXEMUL_FAT_O_TRUNC = 0x08,
    XXEMUL_FAT_O_EXCL = 0x10
};
uint16_t xxemul_fat_file_open(xxemul_fat *fat, const char *path, unsigned flags, xxemul_fat_file **out);
/* Reads up to `count` bytes at the current position; *got may be < count at EOF. */
uint16_t xxemul_fat_file_read(xxemul_fat_file *file, void *buffer, uint32_t count, uint32_t *got);
/* Writes `count` bytes, growing the file and allocating clusters as needed. A zero
 * count truncates/extends the file to the current position (DOS AH=40h, CX=0). */
uint16_t xxemul_fat_file_write(xxemul_fat_file *file, const void *buffer, uint32_t count, uint32_t *put);
/* whence: 0 set, 1 cur, 2 end. Seeking past EOF is allowed; the gap fills with zero on write. */
uint16_t xxemul_fat_file_seek(xxemul_fat_file *file, int64_t offset, int whence, uint64_t *new_position);
uint64_t xxemul_fat_file_size(const xxemul_fat_file *file);
/* Set the file's packed DOS date/time (AH=57h). */
uint16_t xxemul_fat_file_set_time(xxemul_fat_file *file, uint16_t dos_date, uint16_t dos_time);
uint16_t xxemul_fat_file_get_time(xxemul_fat_file *file, uint16_t *dos_date, uint16_t *dos_time);
/* Flushes size and the directory entry; frees the handle. */
uint16_t xxemul_fat_file_close(xxemul_fat_file *file);

/* Wrap an open FAT file as an xx_io_device, so code built on the xx_io device
 * API (DOS/Windows file handles) can read/write/seek/resize it unchanged. The
 * returned device owns `file`: xx_io_close on the device closes the FAT file
 * and frees both. Returns NULL on allocation failure (the caller still owns
 * `file`). */
struct xx_io_device *xxemul_fat_file_as_io(xxemul_fat_file *file);

/* ---- directory enumeration ------------------------------------------------ */
uint16_t xxemul_fat_opendir(xxemul_fat *fat, const char *path, xxemul_fat_dir **out);
/* Returns OK and fills `out` with the next real entry (skips LFN parts, "." and ".."
 * optionally kept), or XXEMUL_FAT_ERR_NO_MORE_FILES at the end. */
uint16_t xxemul_fat_readdir(xxemul_fat_dir *dir, xxemul_fat_entry *out);
void xxemul_fat_closedir(xxemul_fat_dir *dir);

/* ---- namespace mutation --------------------------------------------------- */
uint16_t xxemul_fat_mkdir(xxemul_fat *fat, const char *path);
uint16_t xxemul_fat_rmdir(xxemul_fat *fat, const char *path);
uint16_t xxemul_fat_unlink(xxemul_fat *fat, const char *path);
uint16_t xxemul_fat_rename(xxemul_fat *fat, const char *from, const char *to);
uint16_t xxemul_fat_get_attributes(xxemul_fat *fat, const char *path, uint16_t *attributes);
uint16_t xxemul_fat_set_attributes(xxemul_fat *fat, const char *path, uint16_t attributes);

#endif
