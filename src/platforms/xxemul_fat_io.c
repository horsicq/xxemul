/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* xx_io_device adapter over an open FAT file (see xxemul_fat_file_as_io in
 * xxemul_fat.h). Keeps xxemul_fat.c free of the xx_io device layer so it can be
 * cross-validated standalone; this file is the engine-only bridge. */

#include "xxemul_fat.h"
#include <xxfclib/io/xx_io.h>

#include <stdio.h>
#include <stdlib.h>

typedef struct {
    xx_io_device device;
    xxemul_fat_file *file;
} fat_io_device;

static int fat_io_whence(int whence)
{
    return whence == SEEK_CUR ? 1 : whence == SEEK_END ? 2 : 0;
}

static ssize_t fat_io_read(xx_io_device *self, void *buf, size_t n)
{
    fat_io_device *d = (fat_io_device *)self;
    uint32_t got = 0;
    if (n > 0xFFFFFFFFu) n = 0xFFFFFFFFu;
    if (xxemul_fat_file_read(d->file, buf, (uint32_t)n, &got) != XXEMUL_FAT_OK) return -1;
    return (ssize_t)got;
}

static ssize_t fat_io_write(xx_io_device *self, const void *buf, size_t n)
{
    fat_io_device *d = (fat_io_device *)self;
    uint32_t put = 0;
    if (n > 0xFFFFFFFFu) n = 0xFFFFFFFFu;
    if (xxemul_fat_file_write(d->file, buf, (uint32_t)n, &put) != XXEMUL_FAT_OK) return -1;
    return (ssize_t)put;
}

static int fat_io_seek64(xx_io_device *self, int64_t off, int whence)
{
    fat_io_device *d = (fat_io_device *)self;
    return xxemul_fat_file_seek(d->file, off, fat_io_whence(whence), NULL) == XXEMUL_FAT_OK ? 0 : -1;
}

static int fat_io_seek(xx_io_device *self, long off, int whence)
{
    return fat_io_seek64(self, (int64_t)off, whence);
}

static int64_t fat_io_tell(xx_io_device *self)
{
    fat_io_device *d = (fat_io_device *)self;
    uint64_t pos = 0;
    if (xxemul_fat_file_seek(d->file, 0, 1, &pos) != XXEMUL_FAT_OK) return -1;
    return (int64_t)pos;
}

static int64_t fat_io_total_size(xx_io_device *self)
{
    fat_io_device *d = (fat_io_device *)self;
    return (int64_t)xxemul_fat_file_size(d->file);
}

static int fat_io_resize(xx_io_device *self, int64_t new_size)
{
    fat_io_device *d = (fat_io_device *)self;
    uint64_t saved = 0;
    if (new_size < 0) return -1;
    if (xxemul_fat_file_seek(d->file, 0, 1, &saved) != XXEMUL_FAT_OK) return -1;   /* save cursor */
    if (xxemul_fat_file_seek(d->file, new_size, 0, NULL) != XXEMUL_FAT_OK) return -1;
    if (xxemul_fat_file_write(d->file, NULL, 0, NULL) != XXEMUL_FAT_OK) return -1;  /* truncate/extend */
    xxemul_fat_file_seek(d->file, (int64_t)saved, 0, NULL);                         /* restore cursor */
    return 0;
}

static int fat_io_close(xx_io_device *self)
{
    fat_io_device *d = (fat_io_device *)self;
    uint16_t err = d->file ? xxemul_fat_file_close(d->file) : XXEMUL_FAT_OK;
    free(d);
    return err == XXEMUL_FAT_OK ? 0 : -1;
}

struct xx_io_device *xxemul_fat_file_as_io(xxemul_fat_file *file)
{
    fat_io_device *d;
    if (!file) return NULL;
    d = (fat_io_device *)calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->file = file;
    d->device.read = fat_io_read;
    d->device.write = fat_io_write;
    d->device.seek = fat_io_seek;
    d->device.seek64 = fat_io_seek64;
    d->device.tell = fat_io_tell;
    d->device.close = fat_io_close;
    d->device.total_size = fat_io_total_size;
    d->device.get_total_size = fat_io_total_size;
    d->device.size = fat_io_total_size;
    d->device.resize = fat_io_resize;
    d->device.priv = file;
    return &d->device;
}
