/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Darwin ARM64 file/stdio/time services. Guest code is never executed by the host. */
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif
#include "xxemul_darwin_posix.h"
#include "xxemul_darwin.h"
#include "xxemul_internal.h"
#include "../xxemul_fat.h"
#include "../xxemul_host_path.h"
#include <xxfclib/io/xx_io.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define GUEST_STRING_MAX (1024u * 1024u)
#define GUEST_PATH_MAX 4096
#define POSIX_FILES 128
#define POSIX_VIRTUAL_FILES 4
#define POSIX_VIRTUAL_HANDLES 16
#define POSIX_VIRTUAL_FD_BASE 0x40000000u
#ifdef _WIN32
/* Host files and image files share the descriptor table on Windows. */
#define POSIX_FAT_HANDLES (POSIX_FILES - 3)
#else
#define POSIX_FAT_HANDLES 8
#endif
#define POSIX_FAT_FD_BASE 0x50000000u
#define POSIX_COMM_HANDLES 4
#define POSIX_COMM_FD_BASE 0x60000000u
#define GUEST_VM_PAGE 4096u
#define GUEST_VM_MAX (64u * 1024u * 1024u)

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <utime.h>
#if defined(__APPLE__)
#include <copyfile.h>
#include <sys/attr.h>
#include <sys/xattr.h>
#endif

#define POSIX_DIRS 32
#define GUEST_AT_FDCWD (-2)

struct guest_file {
    int fd;
    FILE *file;
    uint64_t guest;
    unsigned flags;
    unsigned logical_flags, descriptor_flags;
    int owned;
};
struct guest_directory {
    DIR *directory;
    uint64_t guest, entry;
};
struct guest_quarantine {
    uint64_t guest;
    size_t size;
    unsigned char data[4096];
};
#endif

/* Virtual files and page metadata are backed entirely by the emulator on every host. */
struct guest_virtual_file {
    char path[GUEST_PATH_MAX];
    unsigned char *data;
    size_t size;
};
struct guest_virtual_handle {
    int file;
    uint64_t offset;
    int active;
};
struct xxemul_darwin_posix {
    xxemul *emulator;
    uint64_t errno_address;
#ifdef _WIN32
    uint64_t streams[3];
    int open[3], stream_end[3], stream_error[3];
    char root_path[GUEST_PATH_MAX];
    uint64_t read_progress; /* of a stdin call that waits for the keyboard */
    xxemul_darwin_posix_allocate allocate;
    void *allocate_context;
#else
    uint64_t base, tm_address, zone_address, text_address;
    xxemul_darwin_posix_allocate allocate;
    void *allocate_context;
    int root;
    char root_path[GUEST_PATH_MAX];
    struct guest_file files[POSIX_FILES];
    struct guest_directory directories[POSIX_DIRS];
    struct guest_quarantine quarantine[POSIX_DIRS];
    unsigned temp_counter;
    unsigned creation_mask;
    uint32_t signal_mask;
    unsigned char signal_actions[32][16];
#endif
    struct guest_virtual_file virtual_files[POSIX_VIRTUAL_FILES];
    struct guest_virtual_handle virtual_handles[POSIX_VIRTUAL_HANDLES];
    /* FAT disk image mounted at a guest path prefix (Unix has no drive letters).
     * Works on every host, unlike the confined host filesystem above. */
    struct xxemul_fat *image;
    int image_writable;
    char image_prefix[64];
    xxemul_host_mounts mounts; /* host folders at "/mnt/x", on every host */
    struct {
        struct xxemul_fat_file *file;
        struct xx_io_device *io; /* a file of a mounted folder, instead of file */
        int append;
        uint64_t offset;
        int active;
        int writable;
#ifdef _WIN32
        int write_only;
        unsigned stream_flags;
        uint64_t stream;
#endif
    } fat_handles[POSIX_FAT_HANDLES];
    /* Serial ports backed by the shared UART, reached via /dev/cu.* // /dev/tty.*
     * device nodes; works on every host (no confined filesystem needed). */
    struct {
        int active;
        int port;             /* 0-based COM index into the shared UART */
        uint8_t termios[72];  /* struct termios blob, round-tripped by TIOCGETA/SETA */
    } comm_handles[POSIX_COMM_HANDLES];
    uint64_t image_base, image_limit, map_base, map_size, map_next, sparse_limit, dyld_entry;
    unsigned char *image_pages, *map_pages;
};

void xxemul_darwin_posix_set_errno_address(xxemul_darwin_posix *process, uint64_t address)
{
    process->errno_address = address;
}

/* fat_handles serves both mount kinds: a FAT image file or a host folder file. */
static int darwin_mounted_close(xxemul_darwin_posix *p, int slot)
{
    int ok = 1;
    if (p->fat_handles[slot].io) ok = xx_io_close(p->fat_handles[slot].io) == 0;
    else xxemul_fat_file_close(p->fat_handles[slot].file);
    memset(&p->fat_handles[slot], 0, sizeof(p->fat_handles[slot]));
    return ok;
}
static int darwin_mounted_seek(xxemul_darwin_posix *p, int slot, uint64_t offset)
{
    uint64_t position = 0;
    if (p->fat_handles[slot].io) return offset <= INT64_MAX && xx_io_seek64(p->fat_handles[slot].io, (int64_t)offset, SEEK_SET) == 0;
    return xxemul_fat_file_seek(p->fat_handles[slot].file, (int64_t)offset, 0, &position) == XXEMUL_FAT_OK;
}
static int darwin_mounted_read(xxemul_darwin_posix *p, int slot, void *bytes, uint32_t want, uint32_t *got)
{
    if (p->fat_handles[slot].io) {
        ssize_t count = xx_io_read(p->fat_handles[slot].io, bytes, want);
        *got = count > 0 ? (uint32_t)count : 0u;
        return count >= 0;
    }
    return xxemul_fat_file_read(p->fat_handles[slot].file, bytes, want, got) == XXEMUL_FAT_OK;
}
static int darwin_mounted_write(xxemul_darwin_posix *p, int slot, const void *bytes, uint32_t want, uint32_t *put_count)
{
    if (p->fat_handles[slot].io) {
        ssize_t count = xx_io_write(p->fat_handles[slot].io, bytes, want);
        *put_count = count > 0 ? (uint32_t)count : 0u;
        return count >= 0;
    }
    return xxemul_fat_file_write(p->fat_handles[slot].file, bytes, want, put_count) == XXEMUL_FAT_OK;
}

static int guest_range(xxemul_darwin_posix *p, uint64_t address, uint64_t size)
{
    uint64_t relative;
    if (address < p->emulator->region_address) return 0;
    relative = address - p->emulator->region_address;
    return relative <= p->emulator->region_size && size <= p->emulator->region_size - relative;
}
static int put(xxemul_darwin_posix *p, uint64_t a, unsigned n, uint64_t value)
{
    return xxemul_store_integer(p->emulator, a, (uint8_t)n, value) == XXEMUL_STATUS_OK;
}
static int get(xxemul_darwin_posix *p, uint64_t a, unsigned n, uint64_t *value)
{
    return xxemul_load_integer(p->emulator, a, (uint8_t)n, value) == XXEMUL_STATUS_OK;
}

static int guest_errno_value(int value)
{
    switch (value) {
        case EAGAIN: return 35;
        case ENAMETOOLONG: return 63;
        case ENOTEMPTY: return 66;
        case ELOOP: return 62;
        case ENOSYS: return 78;
        case EOVERFLOW: return 84;
        case ENOTSUP: return 45;
        default: return value;
    }
}
static void set_error(xxemul_darwin_posix *p, int error)
{
    (void)put(p, p->errno_address, 4, (unsigned)guest_errno_value(error));
}

static int guest_string(xxemul_darwin_posix *p, uint64_t address, char *out, size_t capacity)
{
    size_t i;
    if (!address || !capacity) {
        errno = EFAULT;
        return 0;
    }
    for (i = 0; i < capacity; ++i) {
        uint64_t ch;
        if (address > UINT64_MAX - i || !get(p, address + i, 1, &ch)) {
            errno = EFAULT;
            return 0;
        }
        out[i] = (char)ch;
        if (!ch) return 1;
    }
    errno = ENAMETOOLONG;
    return 0;
}

#ifndef _WIN32
static uint64_t failure(xxemul_darwin_posix *p, int error, uint64_t result)
{
    set_error(p, error);
    return result;
}

/* Return an opened parent directory and one basename. No component follows
 * a symlink; absolute paths must name this same confined root. */
static int parent_directory_at(xxemul_darwin_posix *p, int guest_directory, const char *path, char leaf[GUEST_PATH_MAX])
{
    char copy[GUEST_PATH_MAX], *cursor, *part, *next;
    int directory;
    size_t root_length = strlen(p->root_path);
    if (!path || !*path) {
        errno = ENOENT;
        return -1;
    }
    if (path[0] == '/') {
        if (strncmp(path, p->root_path, root_length) || (path[root_length] != '/' && path[root_length] != '\0')) {
            errno = EACCES;
            return -1;
        }
        path += root_length;
        while (*path == '/') ++path;
        guest_directory = GUEST_AT_FDCWD;
    }
    if (strlen(path) >= sizeof(copy)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    strcpy(copy, *path ? path : ".");
    if (guest_directory == GUEST_AT_FDCWD) directory = dup(p->root);
    else {
        struct stat st;
        if (guest_directory < 3 || guest_directory >= POSIX_FILES || p->files[guest_directory].fd < 0) {
            errno = EBADF;
            return -1;
        }
        if (fstat(p->files[guest_directory].fd, &st) < 0) return -1;
        if (!S_ISDIR(st.st_mode)) {
            errno = ENOTDIR;
            return -1;
        }
        directory = dup(p->files[guest_directory].fd);
    }
    if (directory < 0) return -1;
    cursor = copy;
    for (;;) {
        while (*cursor == '/') ++cursor;
        part = cursor;
        next = strchr(part, '/');
        if (next) *next++ = '\0';
        if (!strcmp(part, "..")) {
            close(directory);
            errno = EACCES;
            return -1;
        }
        if (!next || !*next) {
            strcpy(leaf, *part ? part : ".");
            return directory;
        }
        if (*part && strcmp(part, ".")) {
            int opened = openat(directory, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            int error = errno;
            close(directory);
            if (opened < 0) {
                errno = error;
                return -1;
            }
            directory = opened;
        }
        cursor = next;
    }
}

static int parent_directory(xxemul_darwin_posix *p, const char *path, char leaf[GUEST_PATH_MAX])
{
    return parent_directory_at(p, GUEST_AT_FDCWD, path, leaf);
}

static int open_guest_path_at(xxemul_darwin_posix *p, int guest_directory, const char *path, int flags, mode_t mode)
{
    char leaf[GUEST_PATH_MAX];
    int parent = parent_directory_at(p, guest_directory, path, leaf), fd, error;
    if (parent < 0) return -1;
    fd = openat(parent, leaf, flags | O_NOFOLLOW | O_CLOEXEC, mode & (mode_t)~p->creation_mask);
    error = errno;
    close(parent);
    errno = error;
    return fd;
}

static int open_guest_path(xxemul_darwin_posix *p, const char *path, int flags, mode_t mode)
{
    return open_guest_path_at(p, GUEST_AT_FDCWD, path, flags, mode);
}

int xxemul_darwin_posix_open_host(xxemul_darwin_posix *p, const char *path, int flags, unsigned mode)
{
    if (!p) {
        errno = EINVAL;
        return -1;
    }
    return open_guest_path(p, path, flags, (mode_t)mode);
}

int xxemul_darwin_posix_dup_host(xxemul_darwin_posix *p, uint64_t guest_fd)
{
    if (!p || guest_fd < 3u || guest_fd >= POSIX_FILES || p->files[guest_fd].fd < 0) {
        errno = EBADF;
        return -1;
    }
    return dup(p->files[guest_fd].fd);
}

static int file_index(xxemul_darwin_posix *p, uint64_t guest)
{
    int i;
    for (i = 0; i < POSIX_FILES; ++i)
        if (p->files[i].fd >= 0 && p->files[i].guest == guest && guest) return i;
    return -1;
}
static int descriptor_valid(xxemul_darwin_posix *p, uint64_t descriptor)
{
    return descriptor < POSIX_FILES && p->files[descriptor].fd >= 0;
}

static unsigned darwin_open_flags(int flags)
{
    unsigned result = (unsigned)(flags & O_ACCMODE);
    if (flags & O_NONBLOCK) result |= 4u;
    if (flags & O_APPEND) result |= 8u;
    return result;
}
static uint64_t pread_guest(xxemul_darwin_posix *p, uint64_t fd, uint64_t address, uint64_t count, uint64_t offset);
static int adopt_descriptor(xxemul_darwin_posix *p, int fd)
{
    int i;
    for (i = 3; i < POSIX_FILES; ++i) {
        if (p->files[i].fd < 0) {
            memset(&p->files[i], 0, sizeof(p->files[i]));
            p->files[i].fd = fd;
            p->files[i].owned = 1;
            {
                int flags = fcntl(fd, F_GETFL);
                p->files[i].logical_flags = flags < 0 ? 0 : darwin_open_flags(flags);
            }
            return i;
        }
    }
    close(fd);
    errno = EMFILE;
    return -1;
}
static void sync_file(xxemul_darwin_posix *p, int index)
{
    struct guest_file *f = &p->files[index];
    unsigned flags = f->flags;
    if (!f->guest) return;
    if (f->file && feof(f->file)) flags |= 0x20u;
    if (f->file && ferror(f->file)) flags |= 0x40u;
    (void)put(p, f->guest, 8, 0); /* _p: buffering remains in the host stdio object. */
    (void)put(p, f->guest + 8, 4, 0);
    (void)put(p, f->guest + 12, 4, 0);
    (void)put(p, f->guest + 16, 2, flags);
    (void)put(p, f->guest + 18, 2, (unsigned)index);
}
static int close_descriptor(xxemul_darwin_posix *p, int index)
{
    struct guest_file *f = &p->files[index];
    int result = 0;
    if (f->owned) result = f->file ? fclose(f->file) : close(f->fd);
    else if (f->file && index != 0) result = fflush(f->file);
    f->file = NULL;
    f->fd = -1;
    f->guest = 0;
    return result;
}

static int mode_flags(const char *mode, int *flags, unsigned *file_flags)
{
    int update;
    if (!mode || !*mode) {
        errno = EINVAL;
        return 0;
    }
    update = strchr(mode, '+') != NULL;
    if (*mode == 'r') *flags = update ? O_RDWR : O_RDONLY;
    else if (*mode == 'w') *flags = (update ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    else if (*mode == 'a') *flags = (update ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    else {
        errno = EINVAL;
        return 0;
    }
    *file_flags = update ? 0x10u : *mode == 'r' ? 4u : 8u;
    return 1;
}

static uint64_t attach_stream(xxemul_darwin_posix *p, int index, const char *mode, unsigned flags)
{
    struct guest_file *f = &p->files[index];
    unsigned char object[160] = {0};
    uint64_t guest;
    FILE *stream;
    if (f->file) {
        errno = EINVAL;
        return 0;
    }
    guest = p->allocate(p->allocate_context, 160);
    if (!guest) {
        errno = ENOMEM;
        return 0;
    }
    if (xxemul_write_memory(p->emulator, guest, object, sizeof(object)) != XXEMUL_STATUS_OK) {
        errno = EFAULT;
        return 0;
    }
    stream = fdopen(f->fd, mode);
    if (!stream) return 0;
    f->file = stream;
    f->guest = guest;
    f->flags = flags;
    sync_file(p, index);
    return guest;
}

xxemul_darwin_posix *xxemul_darwin_posix_create(xxemul *emulator, uint64_t runtime_base, const char *workdir, uint64_t errno_address,
                                                xxemul_darwin_posix_allocate allocate, void *allocate_context)
{
    xxemul_darwin_posix *p;
    int i;
    if (!emulator || !workdir || !allocate) return NULL;
    p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->root = -1;
    for (i = 0; i < POSIX_FILES; ++i) p->files[i].fd = -1;
    p->emulator = emulator;
    p->base = runtime_base;
    p->errno_address = errno_address;
    p->creation_mask = 022u;
    p->allocate = allocate;
    p->allocate_context = allocate_context;
    if (!realpath(workdir, p->root_path)) {
        free(p);
        return NULL;
    }
    p->root = open(p->root_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (p->root < 0) {
        free(p);
        return NULL;
    }
    for (i = 0; i < 3; ++i) {
        p->files[i].fd = i;
        {
            int flags = fcntl(i, F_GETFL);
            p->files[i].logical_flags = flags < 0 ? (i == 0 ? 0u : 1u) : darwin_open_flags(flags);
        }
        p->files[i].file = i == 0 ? stdin : i == 1 ? stdout : stderr;
        p->files[i].guest = runtime_base + UINT64_C(0x1100) + (unsigned)i * 0x100u;
        p->files[i].flags = i == 0 ? 4u : 8u;
        sync_file(p, i);
    }
    /* Shared imported globals: stdinp, stdoutp, stderrp. */
    (void)put(p, runtime_base + 0x1000, 8, p->files[0].guest);
    (void)put(p, runtime_base + 0x1008, 8, p->files[1].guest);
    (void)put(p, runtime_base + 0x1010, 8, p->files[2].guest);
    p->tm_address = allocate(allocate_context, 56);
    p->zone_address = allocate(allocate_context, 64);
    p->text_address = allocate(allocate_context, 1024);
    if (!p->tm_address || !p->zone_address || !p->text_address) {
        xxemul_darwin_posix_destroy(p);
        return NULL;
    }
    return p;
}
#endif

void xxemul_darwin_posix_destroy(xxemul_darwin_posix *p)
{
    int i;
    if (!p) return;
#ifndef _WIN32
    for (i = 0; i < POSIX_FILES; ++i)
        if (p->files[i].fd >= 0 && p->files[i].owned) (void)close_descriptor(p, i);
    for (i = 0; i < POSIX_DIRS; ++i)
        if (p->directories[i].directory) closedir(p->directories[i].directory);
    if (p->root >= 0) close(p->root);
#endif
    for (i = 0; i < POSIX_VIRTUAL_FILES; ++i) free(p->virtual_files[i].data);
    for (i = 0; i < POSIX_FAT_HANDLES; ++i)
        if (p->fat_handles[i].active) (void)darwin_mounted_close(p, (int)i);
    if (p->image) xxemul_fat_close(p->image);
    xxemul_host_mounts_free(&p->mounts);
    free(p->image_pages);
    free(p->map_pages);
    free(p);
}

int xxemul_darwin_posix_configure_vm(xxemul_darwin_posix *p, uint64_t image_base, uint64_t image_limit, uint64_t map_base, uint64_t map_size)
{
    size_t image_count, map_count;
    unsigned char *image_pages, *map_pages;
    if (!p || p->image_pages || image_limit <= image_base || image_limit - image_base > GUEST_VM_MAX || map_size == 0u || map_size > GUEST_VM_MAX ||
        ((image_base | image_limit | map_base | map_size) & (GUEST_VM_PAGE - 1u)) || map_base < image_limit || !guest_range(p, image_base, image_limit - image_base) ||
        !guest_range(p, map_base, map_size))
        return 0;
    image_count = (size_t)((image_limit - image_base) / GUEST_VM_PAGE);
    map_count = (size_t)(map_size / GUEST_VM_PAGE);
    image_pages = malloc(image_count);
    map_pages = calloc(map_count, 1);
    if (!image_pages || !map_pages) {
        free(image_pages);
        free(map_pages);
        return 0;
    }
    memset(image_pages, 0x87, image_count);
    p->image_base = image_base;
    p->image_limit = image_limit;
    p->map_base = map_base;
    p->map_size = map_size;
    p->map_next = map_base;
    p->image_pages = image_pages;
    p->map_pages = map_pages;
    return 1;
}

int xxemul_darwin_posix_set_virtual_file(xxemul_darwin_posix *p, const char *path, const void *bytes, size_t length)
{
    unsigned index;
    unsigned char *copy;
    if (!p || !path || !*path || strlen(path) >= GUEST_PATH_MAX || !bytes || !length || length > GUEST_VM_MAX) return 0;
    for (index = 0; index < POSIX_VIRTUAL_FILES && p->virtual_files[index].data; ++index)
        if (!strcmp(p->virtual_files[index].path, path)) return 0;
    if (index == POSIX_VIRTUAL_FILES || !(copy = malloc(length))) return 0;
    memcpy(copy, bytes, length);
    strcpy(p->virtual_files[index].path, path);
    p->virtual_files[index].data = copy;
    p->virtual_files[index].size = length;
    return 1;
}

uint64_t xxemul_darwin_posix_dyld_entry(const xxemul_darwin_posix *p)
{
    return p ? p->dyld_entry : 0;
}

#ifndef _WIN32
int xxemul_darwin_posix_validate_stream(xxemul_darwin_posix *p, uint64_t stream, int writing)
{
    int index = p ? file_index(p, stream) : -1;
    if (index < 0 || !p->files[index].file || !(p->files[index].flags & (0x10u | (writing ? 8u : 4u)))) {
        errno = EBADF;
        if (p) set_error(p, EBADF);
        return 0;
    }
    return 1;
}

int64_t xxemul_darwin_posix_read_stream(xxemul_darwin_posix *p, uint64_t stream, void *bytes, size_t size)
{
    int index;
    size_t result;
    if (!xxemul_darwin_posix_validate_stream(p, stream, 0)) return -1;
    if ((!bytes && size) || size > INT64_MAX) {
        set_error(p, size > INT64_MAX ? EOVERFLOW : EFAULT);
        return -1;
    }
    if (!size) return 0;
    index = file_index(p, stream);
    errno = 0;
    result = fread(bytes, 1, size, p->files[index].file);
    if (ferror(p->files[index].file)) {
        set_error(p, errno ? errno : EIO);
        sync_file(p, index);
        return result ? (int64_t)result : -1;
    }
    sync_file(p, index);
    return (int64_t)result;
}

int xxemul_darwin_posix_flush_stream(xxemul_darwin_posix *p, uint64_t stream)
{
    int index, result;
    if (!xxemul_darwin_posix_validate_stream(p, stream, 1)) return -1;
    index = file_index(p, stream);
    errno = 0;
    result = fflush(p->files[index].file);
    if (result) set_error(p, errno ? errno : EIO);
    sync_file(p, index);
    return result ? -1 : 0;
}

int64_t xxemul_darwin_posix_write_stream(xxemul_darwin_posix *p, uint64_t stream, const void *bytes, size_t size)
{
    int index;
    size_t result;
    if (!xxemul_darwin_posix_validate_stream(p, stream, 1)) return -1;
    if ((!bytes && size) || size > INT64_MAX) {
        set_error(p, size > INT64_MAX ? EOVERFLOW : EFAULT);
        return -1;
    }
    if (!size) return 0;
    index = file_index(p, stream);
    if ((index == 1 || index == 2) && xxemul_emit_output(p->emulator, index, bytes, size)) return (int64_t)size;
    errno = 0;
    result = fwrite(bytes, 1, size, p->files[index].file);
    if (result != size) set_error(p, errno ? errno : EIO);
    sync_file(p, index);
    return (int64_t)result;
}

static uint64_t transfer(xxemul_darwin_posix *p, int index, uint64_t address, uint64_t size, int writing, int buffered)
{
    unsigned char block[16384];
    uint64_t done = 0;
    if (!guest_range(p, address, size)) return failure(p, EFAULT, UINT64_MAX);
    while (done < size) {
        size_t amount = size - done > sizeof(block) ? sizeof(block) : (size_t)(size - done);
        ssize_t transferred;
        if (writing) {
            if (xxemul_read_memory(p->emulator, address + done, block, amount) != XXEMUL_STATUS_OK) return failure(p, EFAULT, UINT64_MAX);
            if (buffered) transferred = (ssize_t)xxemul_darwin_posix_write_stream(p, p->files[index].guest, block, amount);
            else if ((index == 1 || index == 2) && xxemul_emit_output(p->emulator, index, block, amount)) transferred = (ssize_t)amount;
            else transferred = write(p->files[index].fd, block, amount);
        } else {
            if (buffered) {
                transferred = (ssize_t)fread(block, 1, amount, p->files[index].file);
                if (!transferred && ferror(p->files[index].file)) transferred = -1;
            } else transferred = read(p->files[index].fd, block, amount);
            if (transferred > 0 && xxemul_write_memory(p->emulator, address + done, block, (size_t)transferred) != XXEMUL_STATUS_OK)
                return failure(p, EFAULT, UINT64_MAX);
        }
        if (transferred < 0) {
            set_error(p, errno ? errno : EIO);
            return done ? done : UINT64_MAX;
        }
        done += (uint64_t)transferred;
        if ((size_t)transferred < amount || !buffered) break;
    }
    if (buffered) sync_file(p, index);
    return done;
}

static int write_stat(xxemul_darwin_posix *p, uint64_t address, const struct stat *s)
{
    unsigned char zero[144] = {0};
    if (xxemul_write_memory(p->emulator, address, zero, sizeof(zero)) != XXEMUL_STATUS_OK) return 0;
    if (!put(p, address, 4, (uint32_t)s->st_dev) || !put(p, address + 4, 2, s->st_mode) || !put(p, address + 6, 2, s->st_nlink) || !put(p, address + 8, 8, s->st_ino) ||
        !put(p, address + 16, 4, s->st_uid) || !put(p, address + 20, 4, s->st_gid) || !put(p, address + 24, 4, s->st_rdev))
        return 0;
#ifdef __APPLE__
    if (!put(p, address + 32, 8, (uint64_t)s->st_atimespec.tv_sec) || !put(p, address + 40, 8, (uint64_t)s->st_atimespec.tv_nsec) ||
        !put(p, address + 48, 8, (uint64_t)s->st_mtimespec.tv_sec) || !put(p, address + 56, 8, (uint64_t)s->st_mtimespec.tv_nsec) ||
        !put(p, address + 64, 8, (uint64_t)s->st_ctimespec.tv_sec) || !put(p, address + 72, 8, (uint64_t)s->st_ctimespec.tv_nsec) ||
        !put(p, address + 80, 8, (uint64_t)s->st_birthtimespec.tv_sec) || !put(p, address + 88, 8, (uint64_t)s->st_birthtimespec.tv_nsec) ||
        !put(p, address + 116, 4, s->st_flags) || !put(p, address + 120, 4, s->st_gen))
        return 0;
#else
    if (!put(p, address + 32, 8, (uint64_t)s->st_atim.tv_sec) || !put(p, address + 40, 8, (uint64_t)s->st_atim.tv_nsec) ||
        !put(p, address + 48, 8, (uint64_t)s->st_mtim.tv_sec) || !put(p, address + 56, 8, (uint64_t)s->st_mtim.tv_nsec) ||
        !put(p, address + 64, 8, (uint64_t)s->st_ctim.tv_sec) || !put(p, address + 72, 8, (uint64_t)s->st_ctim.tv_nsec))
        return 0;
#endif
    return put(p, address + 96, 8, (uint64_t)s->st_size) && put(p, address + 104, 8, (uint64_t)s->st_blocks) && put(p, address + 112, 4, (uint32_t)s->st_blksize);
}

static int write_tm(xxemul_darwin_posix *p, uint64_t address, const struct tm *value)
{
    int values[9] = {value->tm_sec, value->tm_min, value->tm_hour, value->tm_mday, value->tm_mon, value->tm_year, value->tm_wday, value->tm_yday, value->tm_isdst};
    unsigned i;
    if (!guest_range(p, address, 56)) return 0;
    for (i = 0; i < 9; ++i)
        if (!put(p, address + i * 4u, 4, (uint32_t)values[i])) return 0;
#if defined(__APPLE__) || defined(__linux__)
    {
        char zone[64];
        snprintf(zone, sizeof(zone), "%s", value->tm_zone ? value->tm_zone : "");
        if (xxemul_write_memory(p->emulator, p->zone_address, zone, strlen(zone) + 1) != XXEMUL_STATUS_OK) return 0;
        return put(p, address + 40, 8, (uint64_t)value->tm_gmtoff) && put(p, address + 48, 8, p->zone_address);
    }
#else
    return put(p, address + 40, 8, 0) && put(p, address + 48, 8, 0);
#endif
}
static int read_tm(xxemul_darwin_posix *p, uint64_t address, struct tm *value)
{
    uint64_t v[9];
    unsigned i;
    memset(value, 0, sizeof(*value));
    if (!guest_range(p, address, 56)) return 0;
    for (i = 0; i < 9; ++i)
        if (!get(p, address + i * 4u, 4, &v[i])) return 0;
    value->tm_sec = (int32_t)v[0];
    value->tm_min = (int32_t)v[1];
    value->tm_hour = (int32_t)v[2];
    value->tm_mday = (int32_t)v[3];
    value->tm_mon = (int32_t)v[4];
    value->tm_year = (int32_t)v[5];
    value->tm_wday = (int32_t)v[6];
    value->tm_yday = (int32_t)v[7];
    value->tm_isdst = (int32_t)v[8];
    return 1;
}

int xxemul_darwin_posix_supports(const char *name)
{
    static const char *const names[] = {"_fopen",
                                        "_fdopen",
                                        "_fclose",
                                        "_fread",
                                        "_fwrite",
                                        "_fseeko",
                                        "_fseek",
                                        "_ftello",
                                        "_ftell",
                                        "_rewind",
                                        "_fflush",
                                        "_clearerr",
                                        "_feof",
                                        "_ferror",
                                        "_fileno",
                                        "_setvbuf",
                                        "_fgets",
                                        "_getc",
                                        "_fgetc",
                                        "_putc",
                                        "_fputc",
                                        "_ungetc",
                                        "_fputs",
                                        "_puts",
                                        "_putchar",
                                        "_open",
                                        "_openat",
                                        "_close",
                                        "_read",
                                        "_write",
                                        "_lseek",
                                        "_stat",
                                        "_lstat",
                                        "_fstat",
                                        "_fstatat",
                                        "_chmod",
                                        "_fchmod",
                                        "_lchmod",
                                        "_chown",
                                        "_fchown",
                                        "_lchown",
                                        "_mkdir",
                                        "_mkdirat",
                                        "_umask",
                                        "_rename",
                                        "_renameat",
                                        "_unlink",
                                        "_unlinkat",
                                        "_symlinkat",
                                        "_rmdir",
                                        "_realpath$DARWIN_EXTSN",
                                        "_ioctl",
                                        "_mkstemp",
                                        "_utime",
                                        "_readlink",
                                        "_opendir",
                                        "_readdir",
                                        "_closedir",
                                        "_time",
                                        "_localtime",
                                        "_gmtime",
                                        "_mktime",
                                        "_asctime",
                                        "_tzset",
                                        "_getpid",
                                        "_isatty",
                                        "_signal",
                                        "_tcgetattr",
                                        "_tcsetattr",
                                        "_strerror",
                                        "_perror",
                                        "_popen",
                                        "_pclose",
                                        "_posix_spawnp",
                                        "_waitpid",
                                        "_access",
                                        "_geteuid",
                                        "_getuid",
                                        "_getgid",
                                        "_getegid",
                                        "_sigaction",
                                        "_localtime_r",
                                        "_strftime",
                                        "_isprint",
                                        "_isspace",
                                        "_iswprint",
                                        "_mbtowc",
                                        "_nl_langinfo",
                                        "_strdup",
                                        "_strcspn",
                                        "_strtol",
                                        "_dup",
                                        "_pread",
                                        "_gettimeofday",
                                        "_futimes",
                                        "_ctime",
                                        "_fchflags",
                                        "_fcopyfile",
                                        "_fgetattrlist",
                                        "_fsetattrlist",
                                        "_pipe",
                                        "_fcntl",
                                        "_poll",
                                        "_sigprocmask",
                                        "_clock_gettime",
                                        "_futimens",
                                        "_fsync",
                                        "_sysconf",
                                        "_getrlimit",
                                        "_fopen$DARWIN_EXTSN",
                                        "_mbrtowc",
                                        "_mbsinit",
                                        "_wcwidth",
                                        "_alarm",
                                        "__qtn_file_alloc",
                                        "__qtn_file_free",
                                        "__qtn_file_init_with_fd",
                                        "__qtn_file_apply_to_fd",
                                        "__qtn_file_apply_to_path"};
    size_t i;
    if (!name) return 0;
    for (i = 0; i < sizeof(names) / sizeof(*names); ++i)
        if (!strcmp(name, names[i])) return 1;
    return 0;
}

/* The int after the named arguments: arm64 has it on the stack, x86-64 in the next register. */
static int variadic_argument(xxemul_darwin_posix *p, unsigned index, uint64_t *value)
{
    if (p->emulator->arch != XXEMUL_ARCH_X86) return get(p, p->emulator->arm.sp, 4, value);
    *value = (uint32_t)p->emulator->arm.gpr[index];
    return 1;
}

int xxemul_darwin_posix_dispatch(xxemul_darwin_posix *p, const char *name, xxemul_status *status)
{
    uint64_t a, b, c, d, result = 0;
    char path[GUEST_PATH_MAX], second[GUEST_PATH_MAX], leaf[GUEST_PATH_MAX];
    int index, operation = -1;
    if (!p || !name || !status || !xxemul_darwin_posix_supports(name)) return 0;
    if (!strcmp(name, "_fopen$DARWIN_EXTSN")) name = "_fopen";
    a = p->emulator->arm.gpr[0];
    b = p->emulator->arm.gpr[1];
    c = p->emulator->arm.gpr[2];
    d = p->emulator->arm.gpr[3];
    (void)d;
    *status = XXEMUL_STATUS_OK;
#define IS(s) (!strcmp(name, s))
#define BAD(e, r)                  \
    do {                           \
        result = failure(p, e, r); \
        goto done;                 \
    } while (0)
    if (IS("_popen") || IS("_pclose") || IS("_posix_spawnp") || IS("_waitpid")) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    if (IS("_pipe")) {
#ifdef F_SETNOSIGPIPE
        int descriptors[2], first, last;
        if (!guest_range(p, a, 8u)) BAD(EFAULT, UINT64_MAX);
        if (pipe(descriptors) < 0) BAD(errno, UINT64_MAX);
        /* A closed guest reader must produce guest EPIPE, never terminate
         * the host interpreter or install a host-global signal handler. */
        if (fcntl(descriptors[1], F_SETNOSIGPIPE, 1) < 0) {
            int error = errno;
            close(descriptors[0]);
            close(descriptors[1]);
            BAD(error, UINT64_MAX);
        }
        (void)fcntl(descriptors[0], F_SETFD, FD_CLOEXEC);
        (void)fcntl(descriptors[1], F_SETFD, FD_CLOEXEC);
        first = adopt_descriptor(p, descriptors[0]);
        if (first < 0) {
            int error = errno;
            close(descriptors[1]);
            BAD(error, UINT64_MAX);
        }
        last = adopt_descriptor(p, descriptors[1]);
        if (last < 0) {
            int error = errno;
            close_descriptor(p, first);
            BAD(error, UINT64_MAX);
        }
        (void)put(p, a, 4, (unsigned)first);
        (void)put(p, a + 4u, 4, (unsigned)last);
#else
        /* No safe per-descriptor suppression is available on this host. */
        BAD(ENOTSUP, UINT64_MAX);
#endif
    } else if (IS("_fcntl")) {
        uint64_t value = 0;
        struct guest_file *file;
        if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        file = &p->files[a];
        if ((b == 2u || b == 4u) && !variadic_argument(p, 2u, &value)) BAD(EFAULT, UINT64_MAX);
        if (b == 1u) result = file->descriptor_flags;                    /* F_GETFD */
        else if (b == 2u) file->descriptor_flags = (unsigned)value & 1u; /* F_SETFD: host CLOEXEC remains enforced */
        else if (b == 3u) {                                              /* F_GETFL */
            if (file->owned) {
                int flags = fcntl(file->fd, F_GETFL);
                if (flags < 0) BAD(errno, UINT64_MAX);
                file->logical_flags = darwin_open_flags(flags);
            }
            result = file->logical_flags;
        } else if (b == 4u) { /* F_SETFL; Darwin's unnamed int argument is on SP. */
            int flags;
            if (value & ~UINT64_C(15)) BAD(ENOTSUP, UINT64_MAX);
            if (!file->owned && (((unsigned)value ^ file->logical_flags) & 12u)) BAD(ENOTSUP, UINT64_MAX);
            if (file->owned) {
                flags = fcntl(file->fd, F_GETFL);
                if (flags < 0) BAD(errno, UINT64_MAX);
                flags = (flags & ~(O_NONBLOCK | O_APPEND)) | ((value & 4u) ? O_NONBLOCK : 0) | ((value & 8u) ? O_APPEND : 0);
                if (fcntl(file->fd, F_SETFL, flags) < 0) BAD(errno, UINT64_MAX);
            }
            /* Inherited host standard descriptors belong to the application;
             * changes to their shared status flags are unsupported. */
            file->logical_flags = (file->logical_flags & 3u) | ((unsigned)value & 12u);
        } else BAD(ENOTSUP, UINT64_MAX);
    } else if (IS("_poll")) {
        struct pollfd descriptors[POSIX_FILES];
        uint16_t invalid[POSIX_FILES];
        unsigned i, ready = 0;
        int timeout = (int32_t)c, polled;
        if (b > POSIX_FILES) BAD(EINVAL, UINT64_MAX);
        if (b && !guest_range(p, a, b * 8u)) BAD(EFAULT, UINT64_MAX);
        if (timeout < -1) BAD(EINVAL, UINT64_MAX);
        for (i = 0; i < (unsigned)b; ++i) {
            uint64_t descriptor, events;
            (void)get(p, a + i * 8u, 4, &descriptor);
            (void)get(p, a + i * 8u + 4u, 2, &events);
            invalid[i] = 0;
            memset(&descriptors[i], 0, sizeof(descriptors[i]));
            if ((int32_t)descriptor < 0) descriptors[i].fd = -1;
            else if (!descriptor_valid(p, descriptor)) {
                descriptors[i].fd = -1;
                invalid[i] = 0x20u;
                ++ready;
            } else descriptors[i].fd = p->files[descriptor].fd;
            if (events & 1u) descriptors[i].events |= POLLIN;
            if (events & 2u) descriptors[i].events |= POLLPRI;
            if (events & 4u) descriptors[i].events |= POLLOUT;
            if (events & 0x40u) descriptors[i].events |= POLLRDNORM;
            if (events & 0x80u) descriptors[i].events |= POLLRDBAND;
            if (events & 0x100u) descriptors[i].events |= POLLWRBAND;
        }
        polled = poll(descriptors, (nfds_t)b, ready ? 0 : timeout);
        if (polled < 0) BAD(errno, UINT64_MAX);
        for (i = 0; i < (unsigned)b; ++i) {
            unsigned returned = invalid[i];
            if (descriptors[i].revents & POLLIN) returned |= 1u;
            if (descriptors[i].revents & POLLPRI) returned |= 2u;
            if (descriptors[i].revents & POLLOUT) returned |= 4u;
            if (descriptors[i].revents & POLLERR) returned |= 8u;
            if (descriptors[i].revents & POLLHUP) returned |= 0x10u;
            if (descriptors[i].revents & POLLNVAL) returned |= 0x20u;
            if (descriptors[i].revents & POLLRDNORM) returned |= 0x40u;
            if (descriptors[i].revents & POLLRDBAND) returned |= 0x80u;
            if (descriptors[i].revents & POLLWRBAND) returned |= 0x100u;
            (void)put(p, a + i * 8u + 6u, 2, returned);
        }
        result = ready + (unsigned)polled;
    } else if (IS("_sigprocmask")) {
        uint64_t mask = 0;
        if ((b && !guest_range(p, b, 4u)) || (c && !guest_range(p, c, 4u))) BAD(EFAULT, UINT64_MAX);
        if (b && (a < 1u || a > 3u)) BAD(EINVAL, UINT64_MAX);
        if (b) (void)get(p, b, 4, &mask);
        if (c) (void)put(p, c, 4, p->signal_mask);
        if (b) {
            if (a == 1u) p->signal_mask |= (uint32_t)mask;
            else if (a == 2u) p->signal_mask &= ~(uint32_t)mask;
            else p->signal_mask = (uint32_t)mask;
            p->signal_mask &= ~((UINT32_C(1) << 8) | (UINT32_C(1) << 16)); /* SIGKILL/SIGSTOP */
        }
    } else if (IS("_clock_gettime")) {
        struct timespec value;
        clockid_t clock;
        if (!guest_range(p, b, 16u)) BAD(EFAULT, UINT64_MAX);
        if (a == 0u) clock = CLOCK_REALTIME;
        else if (a == 6u) clock = CLOCK_MONOTONIC;
        else if (a == 12u) clock = CLOCK_PROCESS_CPUTIME_ID;
        else if (a == 16u) clock = CLOCK_THREAD_CPUTIME_ID;
        else BAD(EINVAL, UINT64_MAX);
        if (clock_gettime(clock, &value) < 0) BAD(errno, UINT64_MAX);
        (void)put(p, b, 8, (uint64_t)value.tv_sec);
        (void)put(p, b + 8u, 8, (uint64_t)value.tv_nsec);
    } else if (IS("_sysconf")) {
        /* Configuration describes this bounded, single-thread guest. */
        if (a == 29u) result = 4096u;
        else if (a == 200u) result = XXEMUL_DARWIN_ARENA_SIZE / 4096u;
        else if (a == 57u || a == 58u) result = 1;
        else if (a == 5u) result = POSIX_FILES;
        else if (a == 3u) result = 100;
        else BAD(EINVAL, UINT64_MAX);
    } else if (IS("_getrlimit")) {
        uint64_t limit;
        if (a > 8u) BAD(EINVAL, UINT64_MAX);
        if (!guest_range(p, b, 16u)) BAD(EFAULT, UINT64_MAX);
        if (a == 2u) limit = XXEMUL_DARWIN_ARENA_SIZE;
        else if (a == 5u) limit = p->emulator->region_size;
        else if (a == 8u) limit = POSIX_FILES;
        else if (a == 7u) limit = 1;
        else if (a == 4u || a == 6u) limit = 0;
        else limit = INT64_MAX;
        (void)put(p, b, 8, limit);
        (void)put(p, b + 8u, 8, limit);
    } else if (IS("_futimens")) {
        struct timespec times[2];
        unsigned i;
        if (a < 3u || !descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        if (b && !guest_range(p, b, 32u)) BAD(EFAULT, UINT64_MAX);
        for (i = 0; b && i < 2u; ++i) {
            uint64_t seconds, nanoseconds;
            (void)get(p, b + i * 16u, 8, &seconds);
            (void)get(p, b + i * 16u + 8u, 8, &nanoseconds);
            if ((int64_t)nanoseconds == -1) times[i].tv_nsec = UTIME_NOW;
            else if ((int64_t)nanoseconds == -2) times[i].tv_nsec = UTIME_OMIT;
            else if (nanoseconds > 999999999u) BAD(EINVAL, UINT64_MAX);
            else times[i].tv_nsec = (long)nanoseconds;
            times[i].tv_sec = (time_t)(int64_t)seconds;
        }
        if (futimens(p->files[a].fd, b ? times : NULL) < 0) BAD(errno, UINT64_MAX);
    } else if (IS("_fsync")) {
        if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        if (fsync(p->files[a].fd) < 0) BAD(errno, UINT64_MAX);
    } else if (IS("_alarm")) {
        /* Timed asynchronous guest signal delivery is not implemented. */
        if (a) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
    } else if (IS("_mbrtowc") || IS("_mbsinit")) {
        uint64_t state = IS("_mbsinit") ? a : d, ch = 0;
        unsigned i;
        if (state && !guest_range(p, state, 128u)) BAD(EFAULT, IS("_mbsinit") ? 0 : UINT64_MAX);
        for (i = 0; state && i < 128u; ++i) {
            (void)get(p, state + i, 1, &ch);
            if (ch) {
                if (IS("_mbsinit")) goto done;
                BAD(92, UINT64_MAX);
            }
        }
        if (IS("_mbsinit")) result = 1;
        else if (!b) result = 0;
        else if (!c) result = UINT64_MAX - 1u;
        else {
            if (!get(p, b, 1, &ch)) BAD(EFAULT, UINT64_MAX);
            if (ch > 127u) BAD(92, UINT64_MAX);
            if (a && !put(p, a, 4, ch)) BAD(EFAULT, UINT64_MAX);
            result = ch ? 1u : 0u;
        }
    } else if (IS("_wcwidth")) {
        result = a == 0 ? 0 : a >= 32u && a <= 126u ? 1 : UINT64_MAX;
    } else if (IS("_dup")) {
        int fd;
        if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        fd = dup(p->files[a].fd);
        if (fd < 0) BAD(errno, UINT64_MAX);
        index = adopt_descriptor(p, fd);
        if (index < 0) BAD(errno, UINT64_MAX);
        result = (uint64_t)index;
    } else if (IS("_pread")) {
        result = pread_guest(p, a, b, c, d);
        if (result == UINT64_MAX) set_error(p, errno);
    } else if (IS("_gettimeofday")) {
        struct timeval tv;
        struct timezone tz;
        if ((a && !guest_range(p, a, 16u)) || (b && !guest_range(p, b, 8u))) BAD(EFAULT, UINT64_MAX);
        if (gettimeofday(&tv, b ? &tz : NULL) < 0) BAD(errno, UINT64_MAX);
        if (a && (!put(p, a, 8, (uint64_t)tv.tv_sec) || !put(p, a + 8u, 4, (uint32_t)tv.tv_usec) || !put(p, a + 12u, 4, 0))) BAD(EFAULT, UINT64_MAX);
        if (b && (!put(p, b, 4, (uint32_t)tz.tz_minuteswest) || !put(p, b + 4u, 4, (uint32_t)tz.tz_dsttime))) BAD(EFAULT, UINT64_MAX);
    } else if (IS("_futimes")) {
        struct timeval times[2];
        unsigned i;
        if (a < 3u || !descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        if (b && !guest_range(p, b, 32u)) BAD(EFAULT, UINT64_MAX);
        for (i = 0; b && i < 2u; ++i) {
            uint64_t seconds, useconds;
            if (!get(p, b + i * 16u, 8, &seconds) || !get(p, b + i * 16u + 8u, 4, &useconds)) BAD(EFAULT, UINT64_MAX);
            if (useconds > 999999u) BAD(EINVAL, UINT64_MAX);
            times[i].tv_sec = (time_t)(int64_t)seconds;
            times[i].tv_usec = (suseconds_t)useconds;
        }
        if (futimes(p->files[a].fd, b ? times : NULL) < 0) BAD(errno, UINT64_MAX);
    } else if (IS("_fchflags") || IS("_fcopyfile") || IS("_fgetattrlist") || IS("_fsetattrlist")) {
        if (a < 3u || !descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
#if defined(__APPLE__)
        if (IS("_fchflags")) {
            if (b > UINT32_MAX) BAD(EINVAL, UINT64_MAX);
            operation = fchflags(p->files[a].fd, (uint32_t)b);
        } else if (IS("_fcopyfile")) {
            if (b < 3u || !descriptor_valid(p, b)) BAD(EBADF, UINT64_MAX);
            /* Only metadata copying is modeled. No guest copyfile state or
             * callback is ever passed to a native library. */
            if (c || (d & ~(uint64_t)(COPYFILE_ACL | COPYFILE_XATTR | COPYFILE_STAT))) BAD(ENOTSUP, UINT64_MAX);
            operation = fcopyfile(p->files[a].fd, p->files[b].fd, NULL, (copyfile_flags_t)d);
        } else {
            struct attrlist attributes;
            unsigned char buffer[36];
            uint64_t value;
            unsigned i;
            uint32_t masks[5];
            if (!guest_range(p, b, 24u) || !get(p, b, 2, &value)) BAD(EFAULT, UINT64_MAX);
            if (value != 5u) BAD(EINVAL, UINT64_MAX);
            if (!get(p, b + 2u, 2, &value)) BAD(EFAULT, UINT64_MAX);
            if (value) BAD(EINVAL, UINT64_MAX);
            for (i = 0; i < 5u; ++i) {
                if (!get(p, b + 4u + i * 4u, 4, &value)) BAD(EFAULT, UINT64_MAX);
                masks[i] = (uint32_t)value;
            }
            /* gzip preserves FinderInfo but clears type/creator codes. Other
             * attribute operations, notably pathname changes, are unsupported. */
            if (masks[0] != ATTR_CMN_FNDRINFO || masks[1] || masks[2] || masks[3] || masks[4] || p->emulator->arm.gpr[4]) BAD(ENOTSUP, UINT64_MAX);
            memset(&attributes, 0, sizeof(attributes));
            attributes.bitmapcount = 5;
            attributes.commonattr = ATTR_CMN_FNDRINFO;
            if (IS("_fgetattrlist")) {
                if (d < sizeof(buffer)) BAD(ERANGE, UINT64_MAX);
                if (!guest_range(p, c, sizeof(buffer))) BAD(EFAULT, UINT64_MAX);
                memset(buffer, 0, sizeof(buffer));
                operation = fgetattrlist(p->files[a].fd, &attributes, buffer, sizeof(buffer), 0);
                if (!operation && xxemul_write_memory(p->emulator, c, buffer, sizeof(buffer)) != XXEMUL_STATUS_OK) BAD(EFAULT, UINT64_MAX);
            } else {
                if (d != 32u) BAD(EINVAL, UINT64_MAX);
                if (xxemul_read_memory(p->emulator, c, buffer, 32u) != XXEMUL_STATUS_OK) BAD(EFAULT, UINT64_MAX);
                operation = fsetattrlist(p->files[a].fd, &attributes, buffer, 32u, 0);
            }
        }
        if (operation < 0) BAD(errno, UINT64_MAX);
#else
        BAD(ENOTSUP, UINT64_MAX);
#endif
    } else if (IS("_isprint") || IS("_iswprint") || IS("_isspace")) {
        result = IS("_isspace") ? (a == 32u || (a >= 9u && a <= 13u)) : (a >= 32u && a <= 126u);
    } else if (IS("_mbtowc")) {
        uint64_t ch;
        if (!b) goto done;           /* C locale has no conversion state. */
        if (!c) BAD(92, UINT64_MAX); /* incomplete C-locale character */
        if (!get(p, b, 1, &ch)) BAD(EFAULT, UINT64_MAX);
        if (ch > 127u) BAD(92, UINT64_MAX); /* Darwin EILSEQ */
        if (a && !put(p, a, 4, ch)) BAD(EFAULT, UINT64_MAX);
        result = ch ? 1u : 0u;
    } else if (IS("_nl_langinfo")) {
        static const char *const values[] = {"US-ASCII",
                                             "%a %b %e %H:%M:%S %Y",
                                             "%m/%d/%y",
                                             "%H:%M:%S",
                                             "%I:%M:%S %p",
                                             "AM",
                                             "PM",
                                             "Sunday",
                                             "Monday",
                                             "Tuesday",
                                             "Wednesday",
                                             "Thursday",
                                             "Friday",
                                             "Saturday",
                                             "Sun",
                                             "Mon",
                                             "Tue",
                                             "Wed",
                                             "Thu",
                                             "Fri",
                                             "Sat",
                                             "January",
                                             "February",
                                             "March",
                                             "April",
                                             "May",
                                             "June",
                                             "July",
                                             "August",
                                             "September",
                                             "October",
                                             "November",
                                             "December",
                                             "Jan",
                                             "Feb",
                                             "Mar",
                                             "Apr",
                                             "May",
                                             "Jun",
                                             "Jul",
                                             "Aug",
                                             "Sep",
                                             "Oct",
                                             "Nov",
                                             "Dec",
                                             "",
                                             "",
                                             "",
                                             "",
                                             "",
                                             ".",
                                             "",
                                             "^[yY]",
                                             "^[nN]"};
        const char *value = a < sizeof(values) / sizeof(*values) ? values[a] : "";
        if (xxemul_write_memory(p->emulator, p->text_address, value, strlen(value) + 1u) != XXEMUL_STATUS_OK) BAD(EFAULT, 0);
        result = p->text_address;
    } else if (IS("_strdup") || IS("_strcspn") || IS("_strtol")) {
        char *text = malloc(GUEST_STRING_MAX);
        if (!text) BAD(ENOMEM, IS("_strdup") ? 0 : UINT64_MAX);
        if (!guest_string(p, a, text, GUEST_STRING_MAX)) {
            int error = errno;
            free(text);
            BAD(error, 0);
        }
        if (IS("_strdup")) {
            size_t size = strlen(text) + 1u;
            result = p->allocate(p->allocate_context, size);
            if (!result) {
                free(text);
                BAD(ENOMEM, 0);
            }
            if (xxemul_write_memory(p->emulator, result, text, size) != XXEMUL_STATUS_OK) {
                free(text);
                BAD(EFAULT, 0);
            }
        } else if (IS("_strcspn")) {
            if (!guest_string(p, b, second, sizeof(second))) {
                int error = errno;
                free(text);
                BAD(error, 0);
            }
            result = strcspn(text, second);
        } else {
            char *end;
            if ((int)c != 0 && ((int)c < 2 || (int)c > 36)) {
                free(text);
                BAD(EINVAL, 0);
            }
            errno = 0;
            result = (uint64_t)(int64_t)strtoll(text, &end, (int)c);
            if (errno) set_error(p, errno);
            if (b && !put(p, b, 8, a + (size_t)(end - text))) {
                free(text);
                BAD(EFAULT, 0);
            }
        }
        free(text);
    } else if (IS("_access")) {
        int parent;
        struct stat sb;
        if (b & ~UINT64_C(7)) BAD(EINVAL, UINT64_MAX);
        if (!guest_string(p, a, path, sizeof(path))) BAD(errno, UINT64_MAX);
        parent = parent_directory(p, path, leaf);
        if (parent < 0) BAD(errno, UINT64_MAX);
        operation = fstatat(parent, leaf, &sb, AT_SYMLINK_NOFOLLOW);
        if (!operation && S_ISLNK(sb.st_mode)) {
            operation = -1;
            errno = ELOOP;
        }
        if (!operation) operation = faccessat(parent, leaf, (int)b, AT_SYMLINK_NOFOLLOW);
        {
            int error = errno;
            close(parent);
            if (operation < 0) BAD(error, UINT64_MAX);
        }
    } else if (IS("_geteuid") || IS("_getuid") || IS("_getgid") || IS("_getegid")) {
        result = IS("_geteuid") ? geteuid() : IS("_getuid") ? getuid() : IS("_getgid") ? getgid() : getegid();
    } else if (IS("_sigaction")) {
        unsigned char action[16];
        if (a == 0u || a >= 32u || a == 9u || a == 17u) BAD(EINVAL, UINT64_MAX);
        if ((b && !guest_range(p, b, 16u)) || (c && !guest_range(p, c, 16u))) BAD(EFAULT, UINT64_MAX);
        if (b && xxemul_read_memory(p->emulator, b, action, 16u) != XXEMUL_STATUS_OK) BAD(EFAULT, UINT64_MAX);
        if (c && xxemul_write_memory(p->emulator, c, p->signal_actions[a], 16u) != XXEMUL_STATUS_OK) BAD(EFAULT, UINT64_MAX);
        if (b) memcpy(p->signal_actions[a], action, 16u);
        /* Stored guest dispositions never install handlers in the host process.
         * Asynchronous signal delivery is outside this single-thread runtime. */
    } else if (IS("_fopen") || IS("_fdopen")) {
        int flags;
        unsigned file_flags;
        if (!guest_string(p, b, second, sizeof(second)) || !mode_flags(second, &flags, &file_flags)) BAD(errno, 0);
        if (IS("_fdopen")) {
            if (!descriptor_valid(p, a)) BAD(EBADF, 0);
            index = (int)a;
        } else {
            int fd;
            if (!guest_string(p, a, path, sizeof(path))) BAD(errno, 0);
            fd = open_guest_path(p, path, flags, 0666);
            if (fd < 0) BAD(errno, 0);
            index = adopt_descriptor(p, fd);
            if (index < 0) BAD(errno, 0);
        }
        result = attach_stream(p, index, second, file_flags);
        if (!result) {
            int error = errno;
            if (IS("_fopen")) (void)close_descriptor(p, index);
            BAD(error, 0);
        }
    } else if (IS("_open") || IS("_openat")) {
        int flags = 0, fd, directory = IS("_openat") ? (int32_t)a : GUEST_AT_FDCWD;
        uint64_t requested = IS("_openat") ? c : b;
        uint64_t mode = 0666;
        if (!guest_string(p, IS("_openat") ? b : a, path, sizeof(path))) BAD(errno, UINT64_MAX);
        if ((requested & 3u) == 3u) BAD(EINVAL, UINT64_MAX);
        flags = (requested & 3u) == 2u ? O_RDWR : (requested & 3u) == 1u ? O_WRONLY : O_RDONLY;
        if (requested & 4u) flags |= O_NONBLOCK;
        if (requested & 0x8u) flags |= O_APPEND;
        if (requested & 0x200u) {
            flags |= O_CREAT;
            if (!variadic_argument(p, IS("_openat") ? 3u : 2u, &mode)) BAD(EFAULT, UINT64_MAX);
        }
        if (requested & 0x400u) flags |= O_TRUNC;
        if (requested & 0x800u) flags |= O_EXCL;
        if (requested & 0x100000u) flags |= O_DIRECTORY;
        if (requested & 0x200000u) {
#ifdef O_SYMLINK
            flags |= O_SYMLINK;
#else
            BAD(ENOTSUP, UINT64_MAX);
#endif
        }
        /* The bridge always enforces no-follow traversal, including Darwin's
         * private no-follow flags used by the system unzip utility. */
        fd = open_guest_path_at(p, directory, path, flags, (mode_t)mode);
        if (fd < 0) BAD(errno, UINT64_MAX);
        index = adopt_descriptor(p, fd);
        if (index < 0) BAD(errno, UINT64_MAX);
        p->files[index].descriptor_flags = (requested & 0x1000000u) ? 1u : 0u;
        result = (uint64_t)index;
    } else if (IS("_close")) {
        if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        operation = close_descriptor(p, (int)a);
        if (operation < 0) BAD(errno, UINT64_MAX);
    } else if (IS("_read") || IS("_write")) {
        if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        result = transfer(p, (int)a, b, c, IS("_write"), 0);
    } else if (IS("_lseek")) {
        off_t offset;
        if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        if (c > 2u) BAD(EINVAL, UINT64_MAX);
        offset = lseek(p->files[a].fd, (off_t)(int64_t)b, (int)c);
        if (offset == (off_t)-1) BAD(errno, UINT64_MAX);
        result = (uint64_t)offset;
    } else if (IS("_fread") || IS("_fwrite")) {
        uint64_t total, transferred;
        index = file_index(p, d);
        if (index < 0 || !p->files[index].file) BAD(EBADF, 0);
        if (!b || !c) {
            result = 0;
            goto done;
        }
        if (c > UINT64_MAX / b) BAD(EOVERFLOW, 0);
        total = b * c;
        transferred = transfer(p, index, a, total, IS("_fwrite"), 1);
        result = transferred == UINT64_MAX ? 0 : transferred / b;
    } else if (IS("_fclose") || IS("_fseeko") || IS("_fseek") || IS("_ftello") || IS("_ftell") || IS("_rewind") || IS("_clearerr") || IS("_feof") || IS("_ferror") ||
               IS("_fileno") || IS("_setvbuf") || IS("_fflush")) {
        if (IS("_fflush") && !a) {
            for (index = 0; index < POSIX_FILES; ++index)
                if (p->files[index].file && fflush(p->files[index].file)) BAD(errno, UINT64_MAX);
            result = 0;
            goto done;
        }
        index = file_index(p, a);
        if (index < 0 || !p->files[index].file) BAD(EBADF, UINT64_MAX);
        if (IS("_fclose")) {
            if (close_descriptor(p, index)) BAD(errno, UINT64_MAX);
        } else if (IS("_fseeko") || IS("_fseek")) {
            if (fseeko(p->files[index].file, (off_t)(int64_t)b, (int)c)) BAD(errno, UINT64_MAX);
            sync_file(p, index);
        } else if (IS("_ftello") || IS("_ftell")) {
            off_t offset = ftello(p->files[index].file);
            if (offset < 0) BAD(errno, UINT64_MAX);
            result = (uint64_t)offset;
        } else if (IS("_rewind")) {
            rewind(p->files[index].file);
            sync_file(p, index);
        } else if (IS("_clearerr")) {
            clearerr(p->files[index].file);
            sync_file(p, index);
        } else if (IS("_feof")) result = (uint64_t)!!feof(p->files[index].file);
        else if (IS("_ferror")) result = (uint64_t)!!ferror(p->files[index].file);
        else if (IS("_fileno")) result = (uint64_t)index;
        else if (IS("_setvbuf")) result = 0; /* retain host-owned buffers */
        else if (fflush(p->files[index].file)) BAD(errno, UINT64_MAX);
    } else if (IS("_getc") || IS("_fgetc") || IS("_putc") || IS("_fputc") || IS("_ungetc") || IS("_putchar")) {
        int input = IS("_getc") || IS("_fgetc"), value;
        index = IS("_putchar") ? 1 : file_index(p, input ? a : b);
        if (index < 0 || !p->files[index].file) BAD(EBADF, UINT64_MAX);
        if (input) value = fgetc(p->files[index].file);
        else if (IS("_ungetc")) value = ungetc((int)a, p->files[index].file);
        else {
            unsigned char byte = (unsigned char)a;
            value = xxemul_darwin_posix_write_stream(p, p->files[index].guest, &byte, 1) == 1 ? byte : EOF;
        }
        sync_file(p, index);
        result = (uint64_t)(int64_t)value;
    } else if (IS("_fgets")) {
        char *buffer;
        index = file_index(p, c);
        if (index < 0 || !p->files[index].file) BAD(EBADF, 0);
        if ((int32_t)b <= 0 || b > GUEST_STRING_MAX || !guest_range(p, a, b)) BAD(EINVAL, 0);
        buffer = malloc((size_t)b);
        if (!buffer) BAD(ENOMEM, 0);
        if (fgets(buffer, (int)b, p->files[index].file)) {
            if (xxemul_write_memory(p->emulator, a, buffer, strlen(buffer) + 1) != XXEMUL_STATUS_OK) {
                free(buffer);
                BAD(EFAULT, 0);
            }
            result = a;
        }
        free(buffer);
        sync_file(p, index);
    } else if (IS("_fputs") || IS("_puts")) {
        char *text = malloc(GUEST_STRING_MAX);
        uint64_t stream;
        if (!text) BAD(ENOMEM, UINT64_MAX);
        if (!guest_string(p, a, text, GUEST_STRING_MAX)) {
            int error = errno;
            free(text);
            BAD(error, UINT64_MAX);
        }
        stream = IS("_puts") ? p->files[1].guest : b;
        if (xxemul_darwin_posix_write_stream(p, stream, text, strlen(text)) != (int64_t)strlen(text)) {
            free(text);
            result = UINT64_MAX;
            goto done;
        }
        free(text);
        if (IS("_puts") && xxemul_darwin_posix_write_stream(p, stream, "\n", 1) != 1) result = UINT64_MAX;
    } else if (IS("_stat") || IS("_lstat") || IS("_fstat") || IS("_fstatat")) {
        struct stat sb;
        uint64_t output = IS("_fstatat") ? c : b;
        if (IS("_fstat")) {
            if (!descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
            operation = fstat(p->files[a].fd, &sb);
        } else {
            int parent;
            if (IS("_fstatat") && (d & ~UINT64_C(0x820))) BAD(EINVAL, UINT64_MAX);
            if (!guest_string(p, IS("_fstatat") ? b : a, path, sizeof(path))) BAD(errno, UINT64_MAX);
            parent = parent_directory_at(p, IS("_fstatat") ? (int32_t)a : GUEST_AT_FDCWD, path, leaf);
            if (parent < 0) BAD(errno, UINT64_MAX);
            operation = fstatat(parent, leaf, &sb, AT_SYMLINK_NOFOLLOW);
            {
                int error = errno;
                close(parent);
                errno = error;
            }
            if (!operation && (IS("_stat") || (IS("_fstatat") && (!(d & 0x20u) || (d & 0x800u)))) && S_ISLNK(sb.st_mode)) BAD(ELOOP, UINT64_MAX);
        }
        if (operation < 0) BAD(errno, UINT64_MAX);
        if (!write_stat(p, output, &sb)) BAD(EFAULT, UINT64_MAX);
    } else if (IS("_fchmod") || IS("_fchown")) {
        if (a < 3u || !descriptor_valid(p, a)) BAD(EBADF, UINT64_MAX);
        operation = IS("_fchmod") ? fchmod(p->files[a].fd, (mode_t)b) : fchown(p->files[a].fd, (uid_t)b, (gid_t)c);
        if (operation < 0) BAD(errno, UINT64_MAX);
    } else if (IS("_chown") || IS("_lchown") || IS("_lchmod")) {
        int parent;
        if (!guest_string(p, a, path, sizeof(path))) BAD(errno, UINT64_MAX);
        parent = parent_directory(p, path, leaf);
        if (parent < 0) BAD(errno, UINT64_MAX);
        if (IS("_lchmod")) operation = fchmodat(parent, leaf, (mode_t)b, AT_SYMLINK_NOFOLLOW);
        else if (IS("_lchown")) operation = fchownat(parent, leaf, (uid_t)b, (gid_t)c, AT_SYMLINK_NOFOLLOW);
        else {
            int fd = openat(parent, leaf, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            if (fd >= 0) {
                operation = fchown(fd, (uid_t)b, (gid_t)c);
                {
                    int error = errno;
                    close(fd);
                    errno = error;
                }
            }
        }
        {
            int error = errno;
            close(parent);
            if (operation < 0) BAD(error, UINT64_MAX);
        }
    } else if (IS("_mkdir") || IS("_mkdirat")) {
        int parent;
        if (!guest_string(p, IS("_mkdirat") ? b : a, path, sizeof(path))) BAD(errno, UINT64_MAX);
        parent = parent_directory_at(p, IS("_mkdirat") ? (int32_t)a : GUEST_AT_FDCWD, path, leaf);
        if (parent < 0) BAD(errno, UINT64_MAX);
        operation = mkdirat(parent, leaf, (mode_t)(IS("_mkdirat") ? c : b) & (mode_t)~p->creation_mask);
        {
            int error = errno;
            close(parent);
            if (operation < 0) BAD(error, UINT64_MAX);
        }
    } else if (IS("_umask")) {
        result = p->creation_mask;
        p->creation_mask = (unsigned)a & 0777u;
    } else if (IS("_chmod") || IS("_utime")) {
        int fd;
        if (!guest_string(p, a, path, sizeof(path))) BAD(errno, UINT64_MAX);
        fd = open_guest_path(p, path, O_RDONLY, 0);
        if (fd < 0) BAD(errno, UINT64_MAX);
        if (IS("_chmod")) operation = fchmod(fd, (mode_t)b);
        else {
            struct timespec times[2];
            uint64_t first, last;
            if (b && (!get(p, b, 8, &first) || !get(p, b + 8, 8, &last))) {
                close(fd);
                BAD(EFAULT, UINT64_MAX);
            }
            if (b) {
                times[0].tv_sec = (time_t)first;
                times[0].tv_nsec = 0;
                times[1].tv_sec = (time_t)last;
                times[1].tv_nsec = 0;
            }
            operation = futimens(fd, b ? times : NULL);
        }
        {
            int error = errno;
            close(fd);
            if (operation < 0) BAD(error, UINT64_MAX);
        }
    } else if (IS("_rename") || IS("_renameat") || IS("_unlink") || IS("_unlinkat") || IS("_rmdir") || IS("_readlink") || IS("_symlinkat")) {
        int parent;
        uint64_t path_address = IS("_renameat") || IS("_unlinkat") ? b : IS("_symlinkat") ? c : a;
        int directory = IS("_renameat") || IS("_unlinkat") ? (int32_t)a : IS("_symlinkat") ? (int32_t)b : GUEST_AT_FDCWD;
        if (!guest_string(p, path_address, path, sizeof(path))) BAD(errno, UINT64_MAX);
        parent = parent_directory_at(p, directory, path, leaf);
        if (parent < 0) BAD(errno, UINT64_MAX);
        if (IS("_rename") || IS("_renameat")) {
            char destination[GUEST_PATH_MAX];
            int other;
            if (!guest_string(p, IS("_renameat") ? d : b, second, sizeof(second))) {
                int error = errno;
                close(parent);
                BAD(error, UINT64_MAX);
            }
            other = parent_directory_at(p, IS("_renameat") ? (int32_t)c : GUEST_AT_FDCWD, second, destination);
            if (other < 0) {
                int error = errno;
                close(parent);
                BAD(error, UINT64_MAX);
            }
            operation = renameat(parent, leaf, other, destination);
            {
                int error = errno;
                close(other);
                errno = error;
            }
        } else if (IS("_symlinkat")) {
            const char *component;
            if (!guest_string(p, a, second, sizeof(second))) {
                int error = errno;
                close(parent);
                BAD(error, UINT64_MAX);
            }
            /* Confined extraction permits only relative targets without an
             * upward path component. The bridge never follows these links. */
            if (second[0] == '/') {
                close(parent);
                BAD(EACCES, UINT64_MAX);
            }
            for (component = second; *component;) {
                size_t length = strcspn(component, "/");
                if (length == 2 && component[0] == '.' && component[1] == '.') {
                    close(parent);
                    BAD(EACCES, UINT64_MAX);
                }
                component += length;
                while (*component == '/') ++component;
            }
            operation = symlinkat(second, parent, leaf);
        } else if (IS("_readlink")) {
            ssize_t length;
            if (c > sizeof(second) || !guest_range(p, b, c)) {
                close(parent);
                BAD(EINVAL, UINT64_MAX);
            }
            length = readlinkat(parent, leaf, second, (size_t)c);
            if (length >= 0) {
                result = (uint64_t)length;
                operation = xxemul_write_memory(p->emulator, b, second, (size_t)length) == XXEMUL_STATUS_OK ? 0 : -1;
            }
        } else {
            if (IS("_unlinkat") && (c & ~UINT64_C(0x28a0))) {
                close(parent);
                BAD(EINVAL, UINT64_MAX);
            }
            operation = unlinkat(parent, leaf, IS("_rmdir") || (IS("_unlinkat") && (c & 0x80u)) ? AT_REMOVEDIR : 0);
        }
        {
            int error = errno;
            close(parent);
            if (operation < 0) BAD(error, UINT64_MAX);
        }
    } else if (IS("_realpath$DARWIN_EXTSN")) {
        const char *component;
        size_t used;
        int fd;
        if (!guest_string(p, a, path, sizeof(path))) BAD(errno, 0);
        fd = open_guest_path(p, path, O_RDONLY, 0);
        if (fd < 0) BAD(errno, 0);
        close(fd);
        used = strlen(p->root_path);
        if (used >= 1024u) BAD(ENAMETOOLONG, 0);
        memcpy(second, p->root_path, used + 1);
        component = path;
        if (*component == '/') component += used; /* already checked against root */
        while (*component) {
            size_t length;
            while (*component == '/') ++component;
            length = strcspn(component, "/");
            if (length && !(length == 1u && *component == '.')) {
                if (used + length + 2u > 1024u) BAD(ENAMETOOLONG, 0);
                if (used == 0u || second[used - 1] != '/') second[used++] = '/';
                memcpy(second + used, component, length);
                used += length;
                second[used] = '\0';
            }
            component += length;
        }
        result = b ? b : p->allocate(p->allocate_context, used + 1u);
        if (!result) BAD(ENOMEM, 0);
        if (xxemul_write_memory(p->emulator, result, second, used + 1u) != XXEMUL_STATUS_OK) BAD(EFAULT, 0);
    } else if (IS("__qtn_file_alloc")) {
        for (index = 0; index < POSIX_DIRS && p->quarantine[index].guest; ++index) {
        }
        if (index == POSIX_DIRS) BAD(ENOMEM, 0);
        result = p->allocate(p->allocate_context, 16);
        if (!result) BAD(ENOMEM, 0);
        p->quarantine[index].guest = result;
        p->quarantine[index].size = 0;
    } else if (IS("__qtn_file_free") || IS("__qtn_file_init_with_fd") || IS("__qtn_file_apply_to_fd") || IS("__qtn_file_apply_to_path")) {
        struct guest_quarantine *q;
        if (IS("__qtn_file_free") && !a) goto done;
        for (index = 0; index < POSIX_DIRS && p->quarantine[index].guest != a; ++index) {
        }
        if (index == POSIX_DIRS || !a) BAD(EINVAL, (uint32_t)EINVAL);
        q = &p->quarantine[index];
        if (IS("__qtn_file_free")) {
            memset(q, 0, sizeof(*q));
            goto done;
        }
#if defined(__APPLE__)
        {
            int fd, owned = 0;
            if (IS("__qtn_file_apply_to_path")) {
                if (!guest_string(p, b, path, sizeof(path))) BAD(errno, (uint32_t)errno);
                fd = open_guest_path(p, path, O_RDONLY, 0);
                owned = 1;
                if (fd < 0) BAD(errno, (uint32_t)errno);
            } else {
                if (b < 3u || !descriptor_valid(p, b)) BAD(EBADF, (uint32_t)EBADF);
                fd = p->files[b].fd;
            }
            if (IS("__qtn_file_init_with_fd")) {
                ssize_t length = fgetxattr(fd, "com.apple.quarantine", q->data, sizeof(q->data), 0, 0);
                if (length >= 0) {
                    q->size = (size_t)length;
                    operation = 0;
                } else operation = -1; /* Missing metadata remains a real error. */
            } else operation = q->size ? fsetxattr(fd, "com.apple.quarantine", q->data, q->size, 0, 0) : 0;
            {
                int error = errno;
                if (owned) close(fd);
                if (operation < 0) BAD(error, (uint32_t)error);
            }
        }
#else
        BAD(ENOTSUP, (uint32_t)ENOTSUP);
#endif
    } else if (IS("_mkstemp")) {
        size_t length;
        unsigned attempt;
        int parent, fd = -1;
        if (!guest_string(p, a, path, sizeof(path))) BAD(errno, UINT64_MAX);
        length = strlen(path);
        if (length < 6 || strcmp(path + length - 6, "XXXXXX")) BAD(EINVAL, UINT64_MAX);
        parent = parent_directory(p, path, leaf);
        if (parent < 0) BAD(errno, UINT64_MAX);
        for (attempt = 0; attempt < 256; ++attempt) {
            static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
            unsigned value = ++p->temp_counter * 2654435761u ^ (unsigned)getpid();
            size_t j;
            for (j = 0; j < 6; ++j) {
                path[length - 6 + j] = alphabet[value % 36];
                value = value / 36u + 17u;
            }
            memcpy(leaf + strlen(leaf) - 6, path + length - 6, 6);
            fd = openat(parent, leaf, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (fd >= 0 || errno != EEXIST) break;
        }
        {
            int error = errno;
            close(parent);
            if (fd < 0) BAD(error, UINT64_MAX);
        }
        if (xxemul_write_memory(p->emulator, a, path, length + 1) != XXEMUL_STATUS_OK) {
            close(fd);
            BAD(EFAULT, UINT64_MAX);
        }
        index = adopt_descriptor(p, fd);
        if (index < 0) BAD(errno, UINT64_MAX);
        result = (uint64_t)index;
    } else if (IS("_opendir")) {
        int fd;
        if (!guest_string(p, a, path, sizeof(path))) BAD(errno, 0);
        for (index = 0; index < POSIX_DIRS && p->directories[index].directory; ++index) {
        }
        if (index == POSIX_DIRS) BAD(EMFILE, 0);
        fd = open_guest_path(p, path, O_RDONLY | O_DIRECTORY, 0);
        if (fd < 0) BAD(errno, 0);
        p->directories[index].directory = fdopendir(fd);
        if (!p->directories[index].directory) {
            int error = errno;
            close(fd);
            BAD(error, 0);
        }
        p->directories[index].guest = p->allocate(p->allocate_context, 16);
        p->directories[index].entry = p->allocate(p->allocate_context, 1048);
        if (!p->directories[index].guest || !p->directories[index].entry) {
            closedir(p->directories[index].directory);
            p->directories[index].directory = NULL;
            BAD(ENOMEM, 0);
        }
        result = p->directories[index].guest;
    } else if (IS("_readdir") || IS("_closedir")) {
        for (index = 0; index < POSIX_DIRS; ++index)
            if (p->directories[index].directory && p->directories[index].guest == a) break;
        if (index == POSIX_DIRS) BAD(EBADF, IS("_readdir") ? 0 : UINT64_MAX);
        if (IS("_closedir")) {
            operation = closedir(p->directories[index].directory);
            p->directories[index].directory = NULL;
            if (operation) BAD(errno, UINT64_MAX);
        } else {
            struct dirent *entry;
            size_t length;
            errno = 0;
            entry = readdir(p->directories[index].directory);
            if (!entry) {
                if (errno) set_error(p, errno);
                result = 0;
                goto done;
            }
            result = p->directories[index].entry;
            length = strlen(entry->d_name);
            if (length > 1023) BAD(ENAMETOOLONG, 0);
            if (!put(p, result, 8, entry->d_ino) || !put(p, result + 8, 8, 0) || !put(p, result + 16, 2, 1048) || !put(p, result + 18, 2, length) ||
                !put(p, result + 20, 1, entry->d_type) || xxemul_write_memory(p->emulator, result + 21, entry->d_name, length + 1) != XXEMUL_STATUS_OK)
                BAD(EFAULT, 0);
        }
    } else if (IS("_time")) {
        time_t now = time(NULL);
        result = (uint64_t)now;
        if (a && !put(p, a, 8, result)) BAD(EFAULT, UINT64_MAX);
    } else if (IS("_ctime")) {
        uint64_t seconds;
        time_t when;
        struct tm value;
        char text[80];
        if (!get(p, a, 8, &seconds)) BAD(EFAULT, 0);
        when = (time_t)(int64_t)seconds;
        if (!localtime_r(&when, &value) || !asctime_r(&value, text)) BAD(errno, 0);
        if (xxemul_write_memory(p->emulator, p->text_address, text, strlen(text) + 1u) != XXEMUL_STATUS_OK) BAD(EFAULT, 0);
        result = p->text_address;
    } else if (IS("_localtime") || IS("_localtime_r") || IS("_gmtime")) {
        uint64_t seconds;
        time_t when;
        struct tm value;
        if (!get(p, a, 8, &seconds)) BAD(EFAULT, 0);
        when = (time_t)(int64_t)seconds;
        if (!(IS("_gmtime") ? gmtime_r(&when, &value) : localtime_r(&when, &value))) BAD(errno, 0);
        result = IS("_localtime_r") ? b : p->tm_address;
        if (!write_tm(p, result, &value)) BAD(EFAULT, 0);
    } else if (IS("_strftime")) {
        struct tm value;
        char *text;
        if (b > GUEST_STRING_MAX || !guest_range(p, a, b) || !guest_string(p, c, path, sizeof(path)) || !read_tm(p, d, &value)) BAD(EFAULT, 0);
#if defined(__APPLE__) || defined(__linux__)
        {
            uint64_t offset, zone;
            if (!get(p, d + 40u, 8, &offset) || !get(p, d + 48u, 8, &zone)) BAD(EFAULT, 0);
            if (zone && !guest_string(p, zone, second, sizeof(second))) BAD(EFAULT, 0);
            value.tm_gmtoff = (long)(int64_t)offset;
            value.tm_zone = zone ? second : NULL;
        }
#endif
        if (!b) goto done;
        text = malloc((size_t)b);
        if (!text) BAD(ENOMEM, 0);
        result = strftime(text, (size_t)b, path, &value);
        if (result && xxemul_write_memory(p->emulator, a, text, (size_t)result + 1u) != XXEMUL_STATUS_OK) {
            free(text);
            BAD(EFAULT, 0);
        }
        free(text);
    } else if (IS("_mktime") || IS("_asctime")) {
        struct tm value;
        if (!read_tm(p, a, &value)) BAD(EFAULT, IS("_asctime") ? 0 : UINT64_MAX);
        if (IS("_mktime")) {
            time_t converted = mktime(&value);
            result = (uint64_t)converted;
            if (!write_tm(p, a, &value)) BAD(EFAULT, UINT64_MAX);
        } else {
            char text[80];
            if (!asctime_r(&value, text)) BAD(errno, 0);
            if (xxemul_write_memory(p->emulator, p->text_address, text, strlen(text) + 1) != XXEMUL_STATUS_OK) BAD(EFAULT, 0);
            result = p->text_address;
        }
    } else if (IS("_tzset")) tzset();
    else if (IS("_getpid")) result = (uint64_t)getpid();
    else if (IS("_isatty")) {
        result = 0;
        set_error(p, ENOTTY);
    } else if (IS("_signal")) result = 0; /* guest handlers are not host signal handlers */
    else if (IS("_tcgetattr") || IS("_tcsetattr") || IS("_ioctl")) BAD(ENOTTY, UINT64_MAX);
    else if (IS("_strerror")) {
        const char *message = strerror((int)a);
        size_t length = strlen(message);
        if (length > 1023) length = 1023;
        if (xxemul_write_memory(p->emulator, p->text_address, message, length) != XXEMUL_STATUS_OK || !put(p, p->text_address + length, 1, 0)) BAD(EFAULT, 0);
        result = p->text_address;
    } else if (IS("_perror")) {
        uint64_t error;
        const char *message;
        if (!get(p, p->errno_address, 4, &error)) BAD(EFAULT, 0);
        if (a && !guest_string(p, a, path, sizeof(path))) BAD(errno, 0);
        if (a && *path) {
            (void)xxemul_darwin_posix_write_stream(p, p->files[2].guest, path, strlen(path));
            (void)xxemul_darwin_posix_write_stream(p, p->files[2].guest, ": ", 2);
        }
        message = strerror((int)error);
        (void)xxemul_darwin_posix_write_stream(p, p->files[2].guest, message, strlen(message));
        (void)xxemul_darwin_posix_write_stream(p, p->files[2].guest, "\n", 1);
    }
done:
    p->emulator->arm.gpr[0] = result;
#undef IS
#undef BAD
    return 1;
}
#endif

static struct guest_virtual_handle *virtual_handle(xxemul_darwin_posix *p, uint64_t fd)
{
    if (fd < POSIX_VIRTUAL_FD_BASE || fd - POSIX_VIRTUAL_FD_BASE >= POSIX_VIRTUAL_HANDLES) return NULL;
    return p->virtual_handles[fd - POSIX_VIRTUAL_FD_BASE].active ? &p->virtual_handles[fd - POSIX_VIRTUAL_FD_BASE] : NULL;
}

static uint64_t pread_guest(xxemul_darwin_posix *p, uint64_t fd, uint64_t address, uint64_t count, uint64_t offset)
{
    struct guest_virtual_handle *handle = virtual_handle(p, fd);
    if (!guest_range(p, address, count)) {
        errno = EFAULT;
        return UINT64_MAX;
    }
    if (offset > INT64_MAX || count > INT64_MAX - offset) {
        errno = EINVAL;
        return UINT64_MAX;
    }
    if (handle) {
        struct guest_virtual_file *file = &p->virtual_files[handle->file];
        uint64_t amount = offset >= file->size ? 0 : file->size - offset;
        if (amount > count) amount = count;
        if (amount && xxemul_write_memory(p->emulator, address, file->data + (size_t)offset, (size_t)amount) != XXEMUL_STATUS_OK) {
            errno = EFAULT;
            return UINT64_MAX;
        }
        return amount;
    }
#ifdef _WIN32
    errno = EBADF;
    return UINT64_MAX;
#else
    unsigned char buffer[16384];
    uint64_t total = 0;
    if (!descriptor_valid(p, fd)) {
        errno = EBADF;
        return UINT64_MAX;
    }
    while (total < count) {
        size_t amount = count - total > sizeof(buffer) ? sizeof(buffer) : (size_t)(count - total);
        ssize_t read_count = pread(p->files[fd].fd, buffer, amount, (off_t)(offset + total));
        if (read_count < 0) return total ? total : UINT64_MAX;
        if (!read_count) break;
        if (xxemul_write_memory(p->emulator, address + total, buffer, (size_t)read_count) != XXEMUL_STATUS_OK) {
            errno = EFAULT;
            return UINT64_MAX;
        }
        total += (uint64_t)read_count;
        if ((size_t)read_count < amount) break;
    }
    return total;
#endif
}

static int mappable_file(xxemul_darwin_posix *p, uint64_t fd)
{
#ifndef _WIN32
    if (descriptor_valid(p, fd)) return 1;
#endif
    return virtual_handle(p, fd) != NULL;
}

static unsigned char *vm_pages(xxemul_darwin_posix *p, uint64_t address, uint64_t length)
{
    if (!p->image_pages || (address & (GUEST_VM_PAGE - 1u))) return NULL;
    if (address >= p->image_base && address <= p->image_limit && length <= p->image_limit - address)
        return p->image_pages + (size_t)((address - p->image_base) / GUEST_VM_PAGE);
    if (address >= p->map_base && address - p->map_base <= p->map_size && length <= p->map_size - (address - p->map_base))
        return p->map_pages + (size_t)((address - p->map_base) / GUEST_VM_PAGE);
    return NULL;
}

/* If `guest` is at or under the mounted image prefix, return the image-relative
 * path (after the prefix and any leading '/'); otherwise NULL. */
static const char *darwin_image_relative(xxemul_darwin_posix *p, const char *guest)
{
    size_t n;
    if (!p->image || !p->image_prefix[0] || !guest) return NULL;
    n = strlen(p->image_prefix);
    if (strncmp(guest, p->image_prefix, n) != 0) return NULL;
    if (guest[n] == '\0') return guest + n;   /* the mount root itself */
    if (guest[n] != '/') return NULL;         /* "/mnt/abc" must not match prefix "/mnt/a" */
    while (guest[n] == '/') ++n;
    return guest + n;
}

static int darwin_fat_slot(xxemul_darwin_posix *p, uint64_t fd)
{
#ifdef _WIN32
    /* Darwin FILE has a 16-bit descriptor field. The console owns 0..2. */
    if (fd >= 3 && fd - 3 < POSIX_FAT_HANDLES && p->fat_handles[fd - 3].io) return (int)(fd - 3);
#endif
    if (fd < POSIX_FAT_FD_BASE || fd - POSIX_FAT_FD_BASE >= POSIX_FAT_HANDLES) return -1;
#ifdef _WIN32
    if (p->fat_handles[fd - POSIX_FAT_FD_BASE].io) return -1;
#endif
    return p->fat_handles[fd - POSIX_FAT_FD_BASE].active ? (int)(fd - POSIX_FAT_FD_BASE) : -1;
}

static unsigned darwin_fat_open_flags(uint64_t b)
{
    unsigned access = (unsigned)(b & 3u);
    unsigned flags = access == 1u ? XXEMUL_FAT_O_WRITE
                   : access == 2u ? (XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE)
                   : XXEMUL_FAT_O_READ;
    if (b & 0x200u) flags |= XXEMUL_FAT_O_CREATE;
    if (b & 0x400u) flags |= XXEMUL_FAT_O_TRUNC;
    if (b & 0x800u) flags |= XXEMUL_FAT_O_EXCL;
    return flags;
}

static uint64_t darwin_fat_read(xxemul_darwin_posix *p, int slot, uint64_t address, uint64_t count, int *error)
{
    unsigned char buffer[16384];
    uint64_t total = 0;
#ifdef _WIN32
    if (p->fat_handles[slot].write_only) { *error = EBADF; return UINT64_MAX; }
#endif
    if (!guest_range(p, address, count)) { *error = EFAULT; return UINT64_MAX; }
    if (!darwin_mounted_seek(p, slot, p->fat_handles[slot].offset)) {
        *error = EINVAL; return UINT64_MAX;
    }
    while (total < count) {
        uint32_t want = count - total > sizeof(buffer) ? (uint32_t)sizeof(buffer) : (uint32_t)(count - total);
        uint32_t got = 0;
        if (!darwin_mounted_read(p, slot, buffer, want, &got)) {
            if (total) break;
            *error = EIO; return UINT64_MAX;
        }
        if (!got) break;
        if (xxemul_write_memory(p->emulator, address + total, buffer, got) != XXEMUL_STATUS_OK) { *error = EFAULT; return UINT64_MAX; }
        total += got;
        if (got < want) break;
    }
    p->fat_handles[slot].offset += total;
    return total;
}

static uint64_t darwin_fat_write(xxemul_darwin_posix *p, int slot, uint64_t address, uint64_t count, int *error)
{
    unsigned char buffer[16384];
    uint64_t total = 0;
    if (!p->fat_handles[slot].writable) { *error = EBADF; return UINT64_MAX; }
    if (!guest_range(p, address, count)) { *error = EFAULT; return UINT64_MAX; }
    if (p->fat_handles[slot].append) {
        int64_t end = xx_io_total_size(p->fat_handles[slot].io);
        if (end >= 0) p->fat_handles[slot].offset = (uint64_t)end;
    }
    if (!darwin_mounted_seek(p, slot, p->fat_handles[slot].offset)) {
        *error = EINVAL; return UINT64_MAX;
    }
    while (total < count) {
        uint32_t want = count - total > sizeof(buffer) ? (uint32_t)sizeof(buffer) : (uint32_t)(count - total);
        uint32_t put = 0;
        if (xxemul_read_memory(p->emulator, address + total, buffer, want) != XXEMUL_STATUS_OK) { *error = EFAULT; return UINT64_MAX; }
        if (!darwin_mounted_write(p, slot, buffer, want, &put)) {
            if (total) break;
            *error = EIO; return UINT64_MAX;
        }
        total += put;
        if (put < want) break;
    }
    p->fat_handles[slot].offset += total;
    return total;
}

/* Mount a FAT12/16/32 image at a guest path prefix (Unix has no drive letters). */
int xxemul_darwin_posix_mount_image(xxemul_darwin_posix *p, const char *prefix, const char *image_path, int writable)
{
    struct xx_io_device *device;
    struct xxemul_fat *image;
    size_t n;
    if (!p || !prefix || !*prefix || !image_path || !*image_path) return 0;
    if (p->image || strlen(prefix) >= sizeof(p->image_prefix)) return 0;
    device = xxemul_host_file_open(image_path, writable ? "r+b" : "rb");
    if (!device) return 0;
    image = xxemul_fat_open(device, writable);
    if (!image) { xx_io_close(device); return 0; }
    p->image = image;
    p->image_writable = writable;
    snprintf(p->image_prefix, sizeof(p->image_prefix), "%s", prefix);
    n = strlen(p->image_prefix);
    while (n > 1u && p->image_prefix[n - 1u] == '/') p->image_prefix[--n] = '\0';
    return 1;
}

int xxemul_darwin_posix_mount_directory(xxemul_darwin_posix *p, const char *prefix, const char *host_directory)
{
    if (!p || !prefix || prefix[0] != '/' || !prefix[1] || (p->image && !strcmp(p->image_prefix, prefix))) return 0;
    return xxemul_host_mounts_add(&p->mounts, prefix, host_directory);
}

/* Open a file of a mounted host folder in a free fat_handles slot. */
static uint64_t darwin_folder_open(xxemul_darwin_posix *p, const char *root, const char *relative, uint64_t flags, int *error)
{
    char host[4096];
    unsigned slot, access = (unsigned)(flags & 3u);
    int kind;
#ifdef _WIN32
    if (access == 3u) { *error = EINVAL; return UINT64_MAX; }
#endif
    uint16_t rc = xxemul_host_resolve(root, relative, host, sizeof(host), (flags & 0x200u) != 0u);
    if (rc) { *error = rc == 5u ? EACCES : ENOENT; return UINT64_MAX; }
    kind = xxemul_host_path_kind(host);
    if (kind == 1 && (flags & 0xa00u) == 0xa00u) { *error = EEXIST; return UINT64_MAX; }
    if (kind != 1 && (kind != 0 || !(flags & 0x200u))) { *error = kind ? EACCES : ENOENT; return UINT64_MAX; }
    for (slot = 0; slot < POSIX_FAT_HANDLES && p->fat_handles[slot].active; ++slot) {
    }
    if (slot == POSIX_FAT_HANDLES) { *error = EMFILE; return UINT64_MAX; }
    if (kind == 0) {
        struct xx_io_device *created = xxemul_host_file_open(host, "w+b");
        if (!created) { *error = EACCES; return UINT64_MAX; }
        (void)xx_io_close(created);
    }
    memset(&p->fat_handles[slot], 0, sizeof(p->fat_handles[slot]));
    p->fat_handles[slot].io = xxemul_host_file_open(host, access ? "r+b" : "rb");
    if (!p->fat_handles[slot].io) { *error = EACCES; return UINT64_MAX; }
    /* On Windows "w+b" can clear the read-only attribute on an existing
     * file. Truncate only through a handle opened with write access. */
    if (kind == 1 && (flags & 0x400u) && access && xx_io_resize(p->fat_handles[slot].io, 0) != 0) {
        (void)xx_io_close(p->fat_handles[slot].io);
        p->fat_handles[slot].io = NULL;
        *error = EIO;
        return UINT64_MAX;
    }
    p->fat_handles[slot].active = 1;
    p->fat_handles[slot].writable = access != 0u;
    p->fat_handles[slot].append = (flags & 8u) != 0u;
#ifdef _WIN32
    p->fat_handles[slot].write_only = access == 1u;
    return 3u + slot;
#else
    return POSIX_FAT_FD_BASE + slot;
#endif
}

#ifdef _WIN32
/* Only a registered mount may introduce an absolute guest path. */
static const char *darwin_host_root(xxemul_darwin_posix *p, const char *path, const char **relative)
{
    const char *root = xxemul_host_mounts_unix(&p->mounts, path, relative);
    if (root) return root;
    if (*path == '/' || *path == '\\' || strchr(path, ':')) return NULL;
    *relative = path;
    return p->root_path;
}
#endif

/* macOS serial device nodes: /dev/cu.* and /dev/tty.*; a trailing digit 0-3
 * selects the COM port (default 0). Returns the 0-based port or -1. */
static int macos_comm_device(const char *path)
{
    size_t n;
    if (!path) return -1;
    if (strncmp(path, "/dev/cu.", 8) != 0 && strncmp(path, "/dev/tty.", 9) != 0) return -1;
    n = strlen(path);
    if (n && path[n - 1u] >= '0' && path[n - 1u] <= '3') return path[n - 1u] - '0';
    return 0;
}

static int macos_comm_slot(xxemul_darwin_posix *p, uint64_t fd)
{
    if (fd < POSIX_COMM_FD_BASE || fd - POSIX_COMM_FD_BASE >= POSIX_COMM_HANDLES) return -1;
    return p->comm_handles[fd - POSIX_COMM_FD_BASE].active ? (int)(fd - POSIX_COMM_FD_BASE) : -1;
}

/* read()/write() on a serial handle, moving bytes between guest RAM and the UART. */
static uint64_t macos_comm_rw(xxemul_darwin_posix *p, int slot, int writing, uint64_t address, uint64_t count, int *error)
{
    uint8_t buffer[4096];
    unsigned port = (unsigned)p->comm_handles[slot].port;
    uint64_t done = 0;
    if (!count) return 0;
    if (!guest_range(p, address, count)) { *error = EFAULT; return UINT64_MAX; }
    while (done < count) {
        size_t chunk = count - done > sizeof(buffer) ? sizeof(buffer) : (size_t)(count - done);
        if (writing) {
            if (xxemul_read_memory(p->emulator, address + done, buffer, chunk) != XXEMUL_STATUS_OK) { *error = EFAULT; return UINT64_MAX; }
            xxemul_serial_transmit(p->emulator, port, buffer, chunk);
            done += chunk;
        } else {
            size_t got = xxemul_serial_read(p->emulator, port, buffer, chunk);
            if (!got) break; /* a non-blocking read of an idle port returns what it has */
            if (xxemul_write_memory(p->emulator, address + done, buffer, got) != XXEMUL_STATUS_OK) { *error = EFAULT; return UINT64_MAX; }
            done += got;
            if (got < chunk) break;
        }
    }
    return done;
}

/* ioctl() on a serial handle. The _IOR/_IOW request's low 16 bits (group|num)
 * identify the command regardless of its length field (which varies by word size). */
static uint64_t macos_comm_ioctl(xxemul_darwin_posix *p, int slot, uint64_t request, uint64_t argp, int *error)
{
    unsigned port = (unsigned)p->comm_handles[slot].port;
    unsigned len = (unsigned)((request >> 16) & 0x1FFFu);
    if (len > sizeof(p->comm_handles[slot].termios)) len = (unsigned)sizeof(p->comm_handles[slot].termios);
    switch (request & 0xFFFFu) {
        case 0x7413u: /* TIOCGETA: hand back the stored termios. */
            if (!guest_range(p, argp, len) || xxemul_write_memory(p->emulator, argp, p->comm_handles[slot].termios, len) != XXEMUL_STATUS_OK) { *error = EFAULT; return UINT64_MAX; }
            return 0;
        case 0x7414u: case 0x7415u: case 0x7416u: /* TIOCSETA / TIOCSETAW / TIOCSETAF */
            if (!guest_range(p, argp, len) || xxemul_read_memory(p->emulator, argp, p->comm_handles[slot].termios, len) != XXEMUL_STATUS_OK) { *error = EFAULT; return UINT64_MAX; }
            return 0;
        case 0x746Au: { /* TIOCMGET: modem input lines from the UART MSR. */
            unsigned msr = xxemul_serial_modem_status(p->emulator, port);
            uint32_t bits = 0u;
            if (msr & 0x10u) bits |= 0x020u; /* TIOCM_CTS */
            if (msr & 0x20u) bits |= 0x100u; /* TIOCM_DSR */
            if (msr & 0x40u) bits |= 0x080u; /* TIOCM_RI  */
            if (msr & 0x80u) bits |= 0x040u; /* TIOCM_CD  */
            if (!put(p, argp, 4, bits)) { *error = EFAULT; return UINT64_MAX; }
            return 0;
        }
        case 0x746Bu: case 0x746Cu: case 0x746Du: /* TIOCMBIC / TIOCMBIS / TIOCMSET */
            return 0;
        case 0x667Fu: { /* FIONREAD: bytes waiting in the receive queue. */
            uint32_t n = xxemul_serial_rx_count(p->emulator, port);
            if (!put(p, argp, 4, n)) { *error = EFAULT; return UINT64_MAX; }
            return 0;
        }
        case 0x7410u: { /* TIOCFLUSH: drain RX when flushing input (FREAD) or everything. */
            uint64_t which = 0; uint8_t tmp[64];
            get(p, argp, 4, &which);
            if (which == 0 || (which & 1u)) while (xxemul_serial_read(p->emulator, port, tmp, sizeof(tmp))) {}
            return 0;
        }
        default:
            *error = ENOTTY;
            return UINT64_MAX;
    }
}

int xxemul_darwin_posix_syscall(xxemul_darwin_posix *p, uint64_t number, xxemul_status *status)
{
    uint64_t *registers, a, b, c, d, e, f, result = 0;
    int error = 0;
    struct guest_virtual_handle *handle;
    if (!p || !status) return 0;
    registers = p->emulator->arm.gpr;
    a = registers[0];
    b = registers[1];
    c = registers[2];
    d = registers[3];
    e = registers[4];
    f = registers[5];
    *status = XXEMUL_STATUS_OK;
    if (number == 5u) {
        char path[GUEST_PATH_MAX];
        unsigned file, slot;
        if (!guest_string(p, a, path, sizeof(path))) {
            error = errno;
            goto finished;
        }
        {
            /* A serial device node is backed by the shared UART, not a file. */
            int cport = macos_comm_device(path);
            if (cport >= 0) {
                unsigned serial_count = 0, parallel_count = 0;
                xxemul_get_ports(p->emulator, &serial_count, &parallel_count);
                if ((unsigned)cport >= serial_count)
                    xxemul_set_ports(p->emulator, (unsigned)cport + 1u, parallel_count);
                p->comm_handles[cport].active = 1;
                p->comm_handles[cport].port = cport;
                result = POSIX_COMM_FD_BASE + (unsigned)cport;
                goto finished;
            }
        }
        {
            const char *relative = NULL, *root = xxemul_host_mounts_unix(&p->mounts, path, &relative);
            if (root) {
                result = darwin_folder_open(p, root, relative, b, &error);
                goto finished;
            }
        }
        {
            const char *relative = darwin_image_relative(p, path);
            if (relative) {
                unsigned fat_flags = darwin_fat_open_flags(b);
                struct xxemul_fat_file *ff = NULL;
                uint16_t rc;
                if ((fat_flags & XXEMUL_FAT_O_WRITE) && !p->image_writable) { error = EACCES; goto finished; }
                for (slot = 0; slot < POSIX_FAT_HANDLES && p->fat_handles[slot].active; ++slot) {
                }
                if (slot == POSIX_FAT_HANDLES) { error = EMFILE; goto finished; }
                rc = xxemul_fat_file_open(p->image, relative, fat_flags, &ff);
                if (rc != XXEMUL_FAT_OK) {
                    error = (rc == XXEMUL_FAT_ERR_FILE_NOT_FOUND || rc == XXEMUL_FAT_ERR_PATH_NOT_FOUND) ? ENOENT
                          : rc == XXEMUL_FAT_ERR_FILE_EXISTS ? EEXIST : EACCES;
                    goto finished;
                }
                p->fat_handles[slot].file = ff;
                p->fat_handles[slot].offset = 0;
                p->fat_handles[slot].active = 1;
                p->fat_handles[slot].writable = (fat_flags & XXEMUL_FAT_O_WRITE) != 0;
                result = POSIX_FAT_FD_BASE + slot;
                goto finished;
            }
        }
        for (file = 0; file < POSIX_VIRTUAL_FILES; ++file)
            if (p->virtual_files[file].data && !strcmp(p->virtual_files[file].path, path)) break;
        if (file < POSIX_VIRTUAL_FILES) {
            if ((b & 3u) != 0u || (b & (0x200u | 0x400u | 0x800u))) {
                error = EACCES;
                goto finished;
            }
            for (slot = 0; slot < POSIX_VIRTUAL_HANDLES && p->virtual_handles[slot].active; ++slot) {
            }
            if (slot == POSIX_VIRTUAL_HANDLES) {
                error = EMFILE;
                goto finished;
            }
            p->virtual_handles[slot].active = 1;
            p->virtual_handles[slot].file = (int)file;
            p->virtual_handles[slot].offset = 0;
            result = POSIX_VIRTUAL_FD_BASE + slot;
        } else {
#ifdef _WIN32
            const char *relative, *root = darwin_host_root(p, path, &relative);
            if (!root) error = EACCES;
            else result = darwin_folder_open(p, root, relative, b, &error);
#else
            int fd;
            int flags = (b & 3u) == 2u ? O_RDWR : (b & 3u) == 1u ? O_WRONLY : O_RDONLY;
            if (b & 8u) flags |= O_APPEND;
            if (b & 0x200u) flags |= O_CREAT;
            if (b & 0x400u) flags |= O_TRUNC;
            if (b & 0x800u) flags |= O_EXCL;
            if (b & 0x100000u) flags |= O_DIRECTORY;
            fd = open_guest_path(p, path, flags, (mode_t)c);
            if (fd < 0) {
                error = errno;
                goto finished;
            }
            fd = adopt_descriptor(p, fd);
            if (fd < 0) {
                error = errno;
                goto finished;
            }
            result = (uint64_t)fd;
#endif
        }
    } else if (number == 54u) {
        int comm_slot = macos_comm_slot(p, a);
        if (comm_slot < 0) error = ENOTTY;
        else result = macos_comm_ioctl(p, comm_slot, b, c, &error);
    } else if (number == 3u || number == 4u || number == 6u) {
        int comm_slot = macos_comm_slot(p, a);
        if (comm_slot >= 0) {
            if (number == 6u) { p->comm_handles[comm_slot].active = 0; result = 0; }
            else result = macos_comm_rw(p, comm_slot, number == 4u, b, c, &error);
            goto finished;
        }
        {
        int fat_slot = darwin_fat_slot(p, a);
        if (fat_slot >= 0) {
            if (number == 6u) {
                if (!darwin_mounted_close(p, fat_slot)) error = EIO;
                result = 0;
            } else if (number == 3u) {
                result = darwin_fat_read(p, fat_slot, b, c, &error);
            } else {
                result = darwin_fat_write(p, fat_slot, b, c, &error);
            }
            goto finished;
        }
        handle = virtual_handle(p, a);
        if (handle) {
            if (number == 6u) handle->active = 0;
            else if (number == 4u) error = EBADF;
            else {
                result = pread_guest(p, a, b, c, handle->offset);
                if (result == UINT64_MAX) error = errno;
                else handle->offset += result;
            }
        } else {
            const char *name = number == 3u ? "_read" : number == 4u ? "_write" : "_close";
            if (!xxemul_darwin_posix_dispatch(p, name, status)) return 0;
            if (*status != XXEMUL_STATUS_OK) return 1;
            result = registers[0];
            if (result == UINT64_MAX) {
                uint64_t guest_error;
                if (!get(p, p->errno_address, 4, &guest_error)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                registers[0] = guest_error;
                p->emulator->arm.pstate |= UINT32_C(0x20000000);
                return 1;
            }
        }
        }
    } else if (number == 153u) {
        result = pread_guest(p, a, b, c, d);
        if (result == UINT64_MAX) error = errno;
    } else if (number == 197u || number == 74u || number == 73u) {
        uint64_t length, address = a;
        unsigned char *pages;
        size_t page_count, i;
        if (!b || b > UINT64_MAX - (GUEST_VM_PAGE - 1u)) {
            error = EINVAL;
            goto finished;
        }
        length = (b + GUEST_VM_PAGE - 1u) & ~UINT64_C(4095);
        if (!p->image_pages) {
            error = ENOTSUP;
            goto finished;
        }
        if (number == 197u) {
            int anonymous = (d & (UINT64_C(0x20) | UINT64_C(0x1000))) != 0u;
            int fixed = (d & UINT64_C(0x10)) != 0u;
            if ((c & ~UINT64_C(7)) || !(d & 2u) || (f & (GUEST_VM_PAGE - 1u))) {
                error = EINVAL;
                goto finished;
            }
            /* UPX reserves __PAGEZERO plus the image as one PROT_NONE span.
             * Only the populated image tail has backing RAM. */
            if (anonymous && !fixed && c == 0u && length > p->map_size && (a == 0u || a == p->image_base) && length > p->image_base && length <= p->image_limit) {
                p->sparse_limit = length;
                result = 0;
                goto finished;
            }
            if (!fixed) address = p->map_next;
            pages = vm_pages(p, address, length);
            if (!pages) {
                error = ENOMEM;
                goto finished;
            }
            if (!anonymous && !mappable_file(p, e)) {
                error = EBADF;
                goto finished;
            }
            memset(p->emulator->region_data + (size_t)(address - p->emulator->region_address), 0, (size_t)length);
            if (!anonymous) {
                uint64_t copied = pread_guest(p, e, address, b, f);
                if (copied == UINT64_MAX) {
                    error = errno;
                    goto finished;
                }
                handle = virtual_handle(p, e);
                if (handle && !strcmp(p->virtual_files[handle->file].path, "/usr/lib/dyld") && f == 0u && b > 0x1000u) p->dyld_entry = address + UINT64_C(0x1000);
            }
            page_count = (size_t)(length / GUEST_VM_PAGE);
            memset(pages, 0x80u | (unsigned)c, page_count);
            if (!fixed) p->map_next = address + length;
            result = address;
        } else {
            pages = vm_pages(p, address, length);
            if (!pages) {
                error = EINVAL;
                goto finished;
            }
            page_count = (size_t)(length / GUEST_VM_PAGE);
            if (number == 74u) {
                if (c & ~UINT64_C(7)) {
                    error = EINVAL;
                    goto finished;
                }
                for (i = 0; i < page_count; ++i)
                    if (!(pages[i] & 0x80u)) {
                        error = ENOMEM;
                        goto finished;
                    }
                /* Protections describe interpreted guest pages. No host page
                 * is made executable and guest memory stays within the region. */
                memset(pages, 0x80u | (unsigned)c, page_count);
            } else {
                memset(pages, 0, page_count);
                memset(p->emulator->region_data + (size_t)(address - p->emulator->region_address), 0, (size_t)length);
                if (p->dyld_entry >= address && p->dyld_entry - address < length) p->dyld_entry = 0;
            }
        }
    } else {
#ifdef _WIN32
        error = ENOSYS;
#else
        return 0;
#endif
    }
finished:
    if (error) {
        set_error(p, error);
        registers[0] = (uint64_t)guest_errno_value(error);
        p->emulator->arm.pstate |= UINT32_C(0x20000000);
    } else {
        registers[0] = result;
        p->emulator->arm.pstate &= ~UINT32_C(0x20000000);
    }
    return 1;
}

#ifdef _WIN32
enum darwin_console_error {
    DARWIN_CONSOLE_EIO = 5,
    DARWIN_CONSOLE_EBADF = 9,
    DARWIN_CONSOLE_ENOMEM = 12,
    DARWIN_CONSOLE_EFAULT = 14,
    DARWIN_CONSOLE_EINVAL = 22,
    DARWIN_CONSOLE_ENOTTY = 25,
    DARWIN_CONSOLE_ERANGE = 34,
    DARWIN_CONSOLE_ENOSYS = 78,
    DARWIN_CONSOLE_EOVERFLOW = 84
};

static void console_error(xxemul_darwin_posix *p, unsigned code)
{
    if (p) (void)xxemul_store_integer(p->emulator, p->errno_address, 4, code);
}

static int console_descriptor(const xxemul_darwin_posix *p, uint64_t descriptor)
{
    return p && descriptor < 3 && p->open[descriptor];
}

static int console_stream(const xxemul_darwin_posix *p, uint64_t stream)
{
    int descriptor;
    if (p) for (descriptor = 0; descriptor < 3; ++descriptor)
        if (p->open[descriptor] && stream == p->streams[descriptor]) return descriptor;
    return -1;
}

static int darwin_file_stream(const xxemul_darwin_posix *p, uint64_t stream)
{
    if (p && stream) {
        for (int i = 0; i < POSIX_FAT_HANDLES; ++i)
            if (p->fat_handles[i].stream == stream) return i;
    }
    return -1;
}

static void darwin_stream_flags(xxemul_darwin_posix *p, int slot, unsigned flags)
{
    p->fat_handles[slot].stream_flags = flags;
    (void)put(p, p->fat_handles[slot].stream + 16u, 2u, flags);
}

static uint64_t darwin_windows_open(xxemul_darwin_posix *p, const char *name, const uint64_t *args, int *error)
{
    char path[GUEST_PATH_MAX], mode[16];
    int stream = !strcmp(name, "_fopen") || !strcmp(name, "_fopen$DARWIN_EXTSN");
    int at = !strcmp(name, "_openat");
    uint64_t flags = args[at + 1], fd;
    const char *root, *relative;
    if (!guest_string(p, args[at], path, sizeof(path))) { *error = errno; return UINT64_MAX; }
    if (at && (int32_t)args[0] != -2 && *path != '/') { *error = EBADF; return UINT64_MAX; }
    if (stream) {
        if (!guest_string(p, args[1], mode, sizeof(mode))) { *error = errno; return UINT64_MAX; }
        if (!*mode || !strchr("rwa", *mode) || mode[1 + strspn(mode + 1, "b+ex")]) {
            *error = EINVAL;
            return UINT64_MAX;
        }
        flags = strchr(mode, '+') ? 2u : *mode == 'r' ? 0u : 1u;
        if (*mode == 'w') flags |= 0x600u; /* O_CREAT | O_TRUNC */
        if (*mode == 'a') flags |= 0x208u; /* O_CREAT | O_APPEND */
        if (strchr(mode, 'x')) flags |= 0x800u;
    }
    root = darwin_host_root(p, path, &relative);
    if (!root) { *error = EACCES; return UINT64_MAX; }
    fd = darwin_folder_open(p, root, relative, flags, error);
    if (*error || !stream) return fd;
    int slot = (int)fd - 3;
    /* A new FILE token must not revive a closed stream at the same fd. */
    unsigned char object[160] = {0};
    uint64_t guest = p->allocate ? p->allocate(p->allocate_context, sizeof(object)) : 0;
    if (!guest || xxemul_write_memory(p->emulator, guest, object, sizeof(object)) != XXEMUL_STATUS_OK ||
        !put(p, guest + 18u, 2u, fd)) {
        (void)darwin_mounted_close(p, slot);
        *error = guest ? EFAULT : ENOMEM;
        return UINT64_MAX;
    }
    p->fat_handles[slot].stream = guest;
    darwin_stream_flags(p, slot, (flags & 3u) == 2u ? 0x10u : (flags & 1u) ? 8u : 4u);
    return guest;
}

static int darwin_windows_change_file(xxemul_darwin_posix *p, uint64_t from, uint64_t to, int rename_file)
{
    char path[GUEST_PATH_MAX], source[GUEST_PATH_MAX], destination[GUEST_PATH_MAX];
    const char *root, *relative;
    uint16_t rc;
    if (!guest_string(p, from, path, sizeof(path))) return errno;
    root = darwin_host_root(p, path, &relative);
    if (!root) return EACCES;
    rc = xxemul_host_resolve(root, relative, source, sizeof(source), 0);
    if (rc) return rc == 5u ? EACCES : ENOENT;
    if (!rename_file) return xxemul_host_file_remove(source) ? errno : 0;
    if (!guest_string(p, to, path, sizeof(path))) return errno;
    const char *target = darwin_host_root(p, path, &relative);
    if (!target) return EACCES;
    if (target != root) return EXDEV;
    rc = xxemul_host_resolve(target, relative, destination, sizeof(destination), 1);
    if (rc) return rc == 5u ? EACCES : ENOENT;
    if (!strcmp(source, destination)) return 0;
    return xxemul_host_file_replace(source, destination, 1) ? 0 : EACCES;
}

static const unsigned char *console_guest_bytes(const xxemul *emulator, uint64_t address, uint64_t size, size_t *available)
{
    uint64_t relative;
    if (address < emulator->region_address) return NULL;
    relative = address - emulator->region_address;
    if (relative > emulator->region_size || size > emulator->region_size - relative) return NULL;
    if (available) *available = emulator->region_size - (size_t)relative;
    return emulator->region_data + (size_t)relative;
}

static const char *console_text(const xxemul_darwin_posix *p, uint64_t address)
{
    size_t available = 0;
    const unsigned char *text = console_guest_bytes(p->emulator, address, 1, &available);
    if (available > GUEST_STRING_MAX) available = GUEST_STRING_MAX;
    return text && memchr(text, '\0', available) ? (const char *)text : NULL;
}

static int64_t console_write(xxemul_darwin_posix *p, int descriptor, const void *bytes, size_t size)
{
    FILE *stream;
    if (!size) return 0;
    if (xxemul_emit_output(p->emulator, descriptor, bytes, size)) return (int64_t)size;
    stream = descriptor == 1 ? stdout : stderr;
    return fwrite(bytes, 1, size, stream) == size && fflush(stream) == 0 ? (int64_t)size : -1;
}

static void console_echo(void *context, const uint8_t *bytes, size_t size)
{
    (void)console_write((xxemul_darwin_posix *)context, 1, bytes, size);
}

static unsigned console_io(xxemul_darwin_posix *p, uint64_t number, uint64_t *result)
{
    const uint64_t *registers = p->emulator->arm.gpr;
    uint64_t descriptor = registers[0], size = registers[2];
    const unsigned char *bytes;
    int64_t transferred;
    *result = 0;
    if (number != 3 && number != 4 && number != 6) return DARWIN_CONSOLE_ENOSYS;
    if (!console_descriptor(p, descriptor)) return DARWIN_CONSOLE_EBADF;
    if (number == 6) {
        p->open[descriptor] = 0;
        return 0;
    }
    if ((number == 3) != (descriptor == 0)) return DARWIN_CONSOLE_EBADF;
    if (size > INT64_MAX) return DARWIN_CONSOLE_EOVERFLOW;
    if (!size) return 0;
    bytes = console_guest_bytes(p->emulator, registers[1], size, NULL);
    if (!bytes) return DARWIN_CONSOLE_EFAULT;
    if (number == 3) return 0; /* the caller reads the keyboard */
    transferred = console_write(p, (int)descriptor, bytes, (size_t)size);
    if (transferred < 0) return DARWIN_CONSOLE_EIO;
    *result = (uint64_t)transferred;
    return 0;
}

int xxemul_darwin_posix_open_host(xxemul_darwin_posix *p, const char *s, int f, unsigned m)
{
    (void)p;
    (void)s;
    (void)f;
    (void)m;
    errno = ENOSYS;
    return -1;
}
int xxemul_darwin_posix_dup_host(xxemul_darwin_posix *p, uint64_t f)
{
    (void)p;
    (void)f;
    errno = ENOSYS;
    return -1;
}
xxemul_darwin_posix *xxemul_darwin_posix_create(xxemul *emulator, uint64_t runtime_base, const char *workdir, uint64_t errno_address,
                                                xxemul_darwin_posix_allocate allocate, void *allocate_context)
{
    xxemul_darwin_posix *p;
    unsigned descriptor;
    if (!emulator || !workdir) return NULL;
    p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    if (!xxemul_host_root_path(p->root_path, sizeof(p->root_path), workdir)) {
        free(p);
        return NULL;
    }
    p->emulator = emulator;
    p->errno_address = errno_address;
    p->allocate = allocate;
    p->allocate_context = allocate_context;
    for (descriptor = 0; descriptor < 3; ++descriptor) {
        uint64_t stream = runtime_base + 0x1100u + descriptor * 0x100u;
        unsigned flags = descriptor == 0 ? 4u | 0x20u : 8u;
        p->open[descriptor] = 1;
        p->streams[descriptor] = stream;
        if (xxemul_store_integer(emulator, runtime_base + 0x1000u + descriptor * 8u, 8, stream) != XXEMUL_STATUS_OK ||
            xxemul_store_integer(emulator, stream + 16u, 2, flags) != XXEMUL_STATUS_OK ||
            xxemul_store_integer(emulator, stream + 18u, 2, descriptor) != XXEMUL_STATUS_OK) {
            free(p);
            return NULL;
        }
    }
    console_error(p, 0);
    return p;
}

int xxemul_darwin_posix_supports(const char *name)
{
    static const char *const names[] = {"_read", "_write", "_close", "_puts", "_fputs", "_fflush", "_open", "_openat", "_fopen",
                                        "_fopen$DARWIN_EXTSN", "_rename", "_remove", "_unlink",
                                        "_fgets", "_getc", "_fgetc", "_getchar", "_fread", "_fwrite", "_putc", "_fputc", "_putchar", "_feof", "_ferror", "_clearerr",
                                        "_fileno", "_fclose", "_setvbuf", "_isatty", "_strcspn", "_strdup", "_strtol"};
    size_t index;
    if (!name) return 0;
    for (index = 0; index < sizeof(names) / sizeof(*names); ++index)
        if (strcmp(name, names[index]) == 0) return 1;
    return 0;
}

int xxemul_darwin_posix_dispatch(xxemul_darwin_posix *p, const char *name, xxemul_status *status)
{
    uint64_t *registers, result = 0;
    unsigned error = 0;
    if (!p || !status || !xxemul_darwin_posix_supports(name)) return 0;
    registers = p->emulator->arm.gpr;
    if (!strcmp(name, "_open") || !strcmp(name, "_openat") || !strcmp(name, "_fopen") || !strcmp(name, "_fopen$DARWIN_EXTSN")) {
        int file_error = 0;
        result = darwin_windows_open(p, name, registers, &file_error);
        if (file_error) {
            set_error(p, file_error);
            if (name[1] == 'f') result = 0;
        }
    } else if (!strcmp(name, "_rename") || !strcmp(name, "_remove") || !strcmp(name, "_unlink")) {
        error = guest_errno_value(darwin_windows_change_file(p, registers[0], registers[1], !strcmp(name, "_rename")));
    } else if ((!strcmp(name, "_read") || !strcmp(name, "_write") || !strcmp(name, "_close")) &&
               darwin_fat_slot(p, registers[0]) >= 0) {
        const int slot = darwin_fat_slot(p, registers[0]);
        int file_error = 0;
        if (!strcmp(name, "_close")) {
            if (!darwin_mounted_close(p, slot)) file_error = EIO;
        } else if (registers[2]) {
            result = !strcmp(name, "_read") ? darwin_fat_read(p, slot, registers[1], registers[2], &file_error)
                                            : darwin_fat_write(p, slot, registers[1], registers[2], &file_error);
        }
        error = guest_errno_value(file_error);
    } else if (!strcmp(name, "_read") && !registers[0] && console_descriptor(p, 0) && registers[2]) {
        unsigned char bytes[1024];
        size_t got, size = registers[2] < sizeof(bytes) ? (size_t)registers[2] : sizeof(bytes);
        *status = xxemul_console_read(p->emulator, bytes, size, "\n", 0,
                                      xxemul_console_interactive(p->emulator) ? console_echo : NULL, p, &got);
        if (*status != XXEMUL_STATUS_OK) return 1; /* wait for the keyboard and repeat the call */
        if (got && xxemul_write_memory(p->emulator, registers[1], bytes, got) != XXEMUL_STATUS_OK) error = DARWIN_CONSOLE_EFAULT;
        else result = got;
    } else if (!strcmp(name, "_read")) error = console_io(p, 3, &result);
    else if (!strcmp(name, "_write")) error = console_io(p, 4, &result);
    else if (!strcmp(name, "_close")) error = console_io(p, 6, &result);
    else if (!strcmp(name, "_puts") || !strcmp(name, "_fputs")) {
        int newline = !strcmp(name, "_puts");
        uint64_t stream = newline ? p->streams[1] : registers[1];
        size_t available = 0;
        const unsigned char *text = console_guest_bytes(p->emulator, registers[0], 1, &available);
        const unsigned char *end;
        if (available > GUEST_STRING_MAX) available = GUEST_STRING_MAX;
        end = text ? memchr(text, '\0', available) : NULL;
        if (!end) error = DARWIN_CONSOLE_EFAULT;
        else if (xxemul_darwin_posix_write_stream(p, stream, text, (size_t)(end - text)) != end - text ||
                 (newline && xxemul_darwin_posix_write_stream(p, stream, "\n", 1) != 1)) result = UINT64_MAX;
    } else if (!strcmp(name, "_fflush")) {
        if (registers[0]) {
            if (xxemul_darwin_posix_flush_stream(p, registers[0]) != 0) result = UINT64_MAX;
        } else {
            for (int i = 0; i < POSIX_FAT_HANDLES; ++i)
                if (p->fat_handles[i].stream && p->fat_handles[i].writable &&
                    xxemul_darwin_posix_flush_stream(p, p->fat_handles[i].stream) != 0) result = UINT64_MAX;
        }
    } else if (!strcmp(name, "_fgets") || !strcmp(name, "_getc") || !strcmp(name, "_fgetc") || !strcmp(name, "_getchar") || !strcmp(name, "_fread")) {
        const uint64_t address = registers[0], item = registers[1];
        const int line = !strcmp(name, "_fgets"), block = !strcmp(name, "_fread");
        const uint64_t stream = line ? registers[2] : block ? registers[3] : !strcmp(name, "_getchar") ? p->streams[0] : registers[0];
        uint64_t wanted = 1;
        if (line) wanted = (int32_t)item > 0 ? (uint64_t)(int32_t)item - 1u : 0;
        if (block) {
            if (item && registers[2] > INT64_MAX / item) error = DARWIN_CONSOLE_EOVERFLOW;
            wanted = item * registers[2];
        }
        const int slot = darwin_file_stream(p, stream);
        if (!error && slot < 0 && console_stream(p, stream) != 0) error = DARWIN_CONSOLE_EBADF;
        else if (!error && (line || block) && (wanted || line) && !console_guest_bytes(p->emulator, address, wanted + (unsigned)line, NULL)) error = DARWIN_CONSOLE_EFAULT;
        if (error) {
            if (slot >= 0) darwin_stream_flags(p, slot, p->fat_handles[slot].stream_flags | 0x40u);
            else if (!console_stream(p, stream)) p->stream_error[0] = 1;
        } else if (slot >= 0 && wanted) {
            unsigned char bytes[4096];
            uint64_t total = 0;
            while (total < wanted) {
                size_t size = line ? 1u : wanted - total > sizeof(bytes) ? sizeof(bytes) : (size_t)(wanted - total);
                int64_t got = xxemul_darwin_posix_read_stream(p, stream, bytes, size);
                if (got <= 0) break;
                if ((line || block) && xxemul_write_memory(p->emulator, address + total, bytes, (size_t)got) != XXEMUL_STATUS_OK) {
                    error = DARWIN_CONSOLE_EFAULT;
                    break;
                }
                total += (size_t)got;
                if ((size_t)got < size || (line && bytes[0] == '\n')) break;
            }
            if (line) {
                if (total && !put(p, address + total, 1, 0)) error = DARWIN_CONSOLE_EFAULT;
                result = total ? address : 0;
            } else if (block) result = total / item;
            else result = total ? bytes[0] : UINT32_MAX;
        }
        else if (wanted) {
            unsigned char bytes[1024];
            size_t got;
            do {
                uint64_t left = wanted - p->read_progress;
                *status = xxemul_console_read(p->emulator, bytes, left < sizeof(bytes) ? (size_t)left : sizeof(bytes), "\n", 0,
                                              xxemul_console_interactive(p->emulator) ? console_echo : NULL, p, &got);
                if (*status != XXEMUL_STATUS_OK) return 1; /* the call is repeated and goes on from read_progress */
                if (!got) p->stream_end[0] = 1;
                else if (line || block) (void)xxemul_write_memory(p->emulator, address + p->read_progress, bytes, got);
                p->read_progress += got;
            } while (got && p->read_progress < wanted && !(line && bytes[got - 1u] == '\n'));
            result = p->read_progress;
            p->read_progress = 0;
            if (line) {
                (void)xxemul_store_integer(p->emulator, address + result, 1, 0);
                result = result ? address : 0;
            } else if (block) result /= item;
            else result = got ? bytes[0] : UINT32_MAX;
        } else if (line && (int32_t)item == 1) {
            (void)xxemul_store_integer(p->emulator, address, 1, 0);
            result = address;
        }
        if (error && (line || block)) {
            console_error(p, error);
            error = 0;
        }
    } else if (!strcmp(name, "_putc") || !strcmp(name, "_fputc") || !strcmp(name, "_putchar")) {
        const unsigned char byte = (unsigned char)registers[0];
        const uint64_t stream = !strcmp(name, "_putchar") ? p->streams[1] : registers[1];
        result = xxemul_darwin_posix_write_stream(p, stream, &byte, 1) == 1 ? byte : UINT32_MAX;
    } else if (!strcmp(name, "_fwrite")) {
        const uint64_t item = registers[1], count = registers[2];
        const unsigned char *bytes;
        if (item && count > INT64_MAX / item) error = DARWIN_CONSOLE_EOVERFLOW;
        else if (item && count) {
            bytes = console_guest_bytes(p->emulator, registers[0], item * count, NULL);
            if (!bytes) error = DARWIN_CONSOLE_EFAULT;
            else {
                int64_t written = xxemul_darwin_posix_write_stream(p, registers[3], bytes, (size_t)(item * count));
                if (written >= 0) result = (uint64_t)written / item;
            }
        }
        if (error) {
            console_error(p, error);
            error = 0;
        }
    } else if (!strcmp(name, "_feof") || !strcmp(name, "_ferror") || !strcmp(name, "_clearerr") || !strcmp(name, "_fileno") || !strcmp(name, "_fclose") ||
               !strcmp(name, "_setvbuf")) {
        const int descriptor = console_stream(p, registers[0]);
        const int slot = darwin_file_stream(p, registers[0]);
        if (slot >= 0) {
            unsigned flags = p->fat_handles[slot].stream_flags;
            if (!strcmp(name, "_feof")) result = (flags & 0x20u) != 0;
            else if (!strcmp(name, "_ferror")) result = (flags & 0x40u) != 0;
            else if (!strcmp(name, "_clearerr")) darwin_stream_flags(p, slot, flags & ~0x60u);
            else if (!strcmp(name, "_fileno")) result = 3u + slot;
            else if (!strcmp(name, "_fclose") && !darwin_mounted_close(p, slot)) error = DARWIN_CONSOLE_EIO;
        } else if (descriptor < 0) error = DARWIN_CONSOLE_EBADF;
        else if (!strcmp(name, "_feof")) result = p->stream_end[descriptor];
        else if (!strcmp(name, "_ferror")) result = p->stream_error[descriptor];
        else if (!strcmp(name, "_clearerr")) p->stream_end[descriptor] = p->stream_error[descriptor] = 0;
        else if (!strcmp(name, "_fileno")) result = (uint64_t)descriptor;
        else if (!strcmp(name, "_fclose")) p->open[descriptor] = 0;
    } else if (!strcmp(name, "_isatty")) {
        if (darwin_fat_slot(p, registers[0]) >= 0) console_error(p, DARWIN_CONSOLE_ENOTTY);
        else if (!console_descriptor(p, registers[0])) {
            console_error(p, DARWIN_CONSOLE_EBADF);
        } else if (xxemul_console_interactive(p->emulator)) result = 1;
        else console_error(p, DARWIN_CONSOLE_ENOTTY);
    } else if (!strcmp(name, "_strcspn") || !strcmp(name, "_strdup") || !strcmp(name, "_strtol")) {
        const char *text = console_text(p, registers[0]), *other = !strcmp(name, "_strcspn") ? console_text(p, registers[1]) : "";
        if (!text || !other) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (!strcmp(name, "_strcspn")) result = strcspn(text, other);
        else if (!strcmp(name, "_strdup")) {
            const size_t size = strlen(text) + 1u;
            result = p->allocate ? p->allocate(p->allocate_context, size) : 0;
            if (!result) console_error(p, DARWIN_CONSOLE_ENOMEM);
            else (void)xxemul_write_memory(p->emulator, result, text, size);
        } else {
            char *stop = (char *)text;
            const int base = (int32_t)registers[2];
            if (base < 0 || base == 1 || base > 36) console_error(p, DARWIN_CONSOLE_EINVAL);
            else {
                errno = 0;
                result = (uint64_t)strtoll(text, &stop, base);
                if (errno == ERANGE) console_error(p, DARWIN_CONSOLE_ERANGE);
            }
            if (registers[1] && xxemul_store_integer(p->emulator, registers[1], 8, registers[0] + (uint64_t)(stop - text)) != XXEMUL_STATUS_OK) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
    } else error = DARWIN_CONSOLE_ENOSYS;
    if (error) {
        console_error(p, error);
        result = strcmp(name, "_fopen") == 0 ? 0 : UINT64_MAX;
    }
    registers[0] = result;
    *status = XXEMUL_STATUS_OK;
    return 1;
}
int xxemul_darwin_posix_validate_stream(xxemul_darwin_posix *p, uint64_t stream, int writing)
{
    int slot = darwin_file_stream(p, stream);
    if (slot >= 0) {
        if (writing ? p->fat_handles[slot].writable : !p->fat_handles[slot].write_only) return 1;
        darwin_stream_flags(p, slot, p->fat_handles[slot].stream_flags | 0x40u);
    }
    int descriptor = console_stream(p, stream);
    if (descriptor >= 0 && (writing ? descriptor != 0 : descriptor == 0)) return 1;
    console_error(p, DARWIN_CONSOLE_EBADF);
    return 0;
}
int xxemul_darwin_posix_flush_stream(xxemul_darwin_posix *p, uint64_t stream)
{
    int slot = darwin_file_stream(p, stream);
    if (slot < 0) return xxemul_darwin_posix_validate_stream(p, stream, 1) ? 0 : -1;
    if (!p->fat_handles[slot].writable || xx_io_file_flush(p->fat_handles[slot].io)) return 0;
    darwin_stream_flags(p, slot, p->fat_handles[slot].stream_flags | 0x40u);
    console_error(p, DARWIN_CONSOLE_EIO);
    return -1;
}
int64_t xxemul_darwin_posix_read_stream(xxemul_darwin_posix *p, uint64_t stream, void *bytes, size_t size)
{
    if (!xxemul_darwin_posix_validate_stream(p, stream, 0)) return -1;
    if ((!bytes && size) || size > INT64_MAX) {
        console_error(p, size > INT64_MAX ? DARWIN_CONSOLE_EOVERFLOW : DARWIN_CONSOLE_EFAULT);
        return -1;
    }
    const int slot = darwin_file_stream(p, stream);
    if (slot < 0 || !size) return 0;
    if (darwin_mounted_seek(p, slot, p->fat_handles[slot].offset)) {
        ssize_t got = xx_io_read(p->fat_handles[slot].io, bytes, size);
        if (got >= 0) {
            p->fat_handles[slot].offset += (uint64_t)got;
            if ((size_t)got < size) darwin_stream_flags(p, slot, p->fat_handles[slot].stream_flags | 0x20u);
            return got;
        }
    }
    darwin_stream_flags(p, slot, p->fat_handles[slot].stream_flags | 0x40u);
    console_error(p, DARWIN_CONSOLE_EIO);
    return -1;
}
int64_t xxemul_darwin_posix_write_stream(xxemul_darwin_posix *p, uint64_t stream, const void *bytes, size_t size)
{
    int slot = darwin_file_stream(p, stream);
    int descriptor = console_stream(p, stream);
    int64_t result;
    if (!xxemul_darwin_posix_validate_stream(p, stream, 1)) return -1;
    if ((!bytes && size) || size > INT64_MAX) {
        console_error(p, size > INT64_MAX ? DARWIN_CONSOLE_EOVERFLOW : DARWIN_CONSOLE_EFAULT);
        return -1;
    }
    if (slot >= 0) {
        int64_t offset = p->fat_handles[slot].append ? xx_io_total_size(p->fat_handles[slot].io) : (int64_t)p->fat_handles[slot].offset;
        if (!size) return 0;
        result = offset < 0 || !darwin_mounted_seek(p, slot, (uint64_t)offset) ? -1 : xx_io_write(p->fat_handles[slot].io, bytes, size);
        if (result > 0) p->fat_handles[slot].offset = (uint64_t)offset + (uint64_t)result;
        if (result != (int64_t)size) {
            darwin_stream_flags(p, slot, p->fat_handles[slot].stream_flags | 0x40u);
            console_error(p, DARWIN_CONSOLE_EIO);
        }
        return result;
    }
    result = console_write(p, descriptor, bytes, size);
    if (result < 0) console_error(p, DARWIN_CONSOLE_EIO);
    return result;
}
#endif
