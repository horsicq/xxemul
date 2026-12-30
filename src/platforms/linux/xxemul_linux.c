/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "platforms/windows/xxemul_windows_context.h"
#include "xxemul_linux.h"
#include "xxemul_internal.h"
#include "xxemul_x86_features.h"
#include "xxemul_x86_x87_env.h"
#include "xxemul_state.h"
#include <xxemul/xxemul_elf.h>
#include "../xxemul_fat.h"
#include "../xxemul_host_path.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINUX_MAX_FDS 64
#define LINUX_MAX_FILES 256 /* open files of all processes together */
#define LINUX_FILES_END(process) ((int)(process)->files[0].size) /* all used ones are below it; 0..2 stand for the streams */
#define LINUX_MAX_MAPS 128
#define LINUX_MAX_FILE (64u * 1024u * 1024u)
#define LINUX_MAX_MAP (128u * 1024u * 1024u)
#define FREEBSD_MAX_MAP (1024u * 1024u * 1024u) /* Go reserves address space in big pieces */
#define LINUX_MAX_EXEC_STRINGS 1024u
#define LINUX_PAGE UINT64_C(4096)
#define LINUX_NSIG 64u   /* signal numbers 1..63 have an action slot. */

#define LINUX_EPERM 1
#define LINUX_ENOENT 2
#define LINUX_EIO 5
#define LINUX_EBADF 9
#define LINUX_ENOMEM 12
#define LINUX_EACCES 13
#define LINUX_EFAULT 14
#define LINUX_EINVAL 22
#define LINUX_ENOTTY 25
#define LINUX_EMFILE 24
#define LINUX_EFBIG 27
#define LINUX_ENOSYS 38

/* Keep regular descriptions and kqueues at 0 and 1 for snapshots.
 * Special descriptions own their state in data, shared by dup and fork. */
enum {
    BSD_REGULAR, BSD_KQUEUE, BSD_LOCAL_STREAM, BSD_LOCAL_DGRAM, BSD_LOCAL_SEQPACKET,
    BSD_PTY_MASTER, BSD_PTY_SLAVE, TUX_EVENTFD, TUX_TIMERFD, TUX_SIGNALFD, TUX_EPOLL, TUX_INOTIFY
};
#define BSD_LOCAL_FILE(file) ((file)->kind >= BSD_LOCAL_STREAM && (file)->kind <= BSD_PTY_SLAVE)

/* files[] holds open file descriptions (indexes 3..LINUX_MAX_FILES-1);
 * fd_table maps a descriptor number to one: 0..2 = host stdio stream,
 * 3.. = files[] index, -1 = closed. dup'd descriptors share a description
 * (and its offset); refs counts the descriptors that refer to it. */
typedef struct linux_file {
    int used;
    int open;
    int refs;
    int writable;
    int dirty;
    int self;
    int image_backed; /* data served from / written back to the mounted FAT image */
    struct xxemul_fat *image; /* the image to flush to, when image_backed */
    uint8_t *data;
    size_t size;
    size_t capacity;
    uint64_t offset;
    int comm_port;            /* -1 = not a serial device; else 0-based COM index. */
    int net_sock;             /* -1 = not a socket; else loopback socket id. */
    int kind;                 /* BSD_REGULAR, BSD_KQUEUE or a virtual device */
    int directory;            /* data holds the directory entries of guest_path */
    int discard;              /* 1 /dev/null, 2 /dev/zero, 3 /dev/urandom */
    unsigned status;          /* BSD: O_NONBLOCK (4), O_APPEND (8), and the access mode xor O_RDWR */
    int pipe;                 /* 1: reads take from the front of data, writes append; BSD_PIPE_READ, BSD_PIPE_WRITE: one end */
    int peer;                 /* the other end of such a pipe, or -1; the bytes are with the one that reads */
    uint64_t inode_hash;
    uint64_t modified;        /* Linux on the BSD layer: when the data changed, in ns since 1970; 0 unknown */
    char guest_path[1024];
    uint8_t comm_termios[44]; /* struct termios blob, round-tripped by TCGETS/TCSETS. */
    int async;                /* O_ASYNC: deliver SIGIO to the owner on serial input. */
    int rx_idle;             /* edge detector: 1 while the receive queue is empty. */
    char host_path[1024]; /* host path, or the FAT-relative path when image_backed */
    unsigned detached_mode;   /* BSD: permissions retained by an unlinked description, plus 010000 */
} linux_file;

typedef struct linux_map {
    int used;
    int shared;
    int common;               /* shared memory without a file: becomes one at fork */
    int fd;
    uint64_t generation;
    uint64_t base;
    uint64_t size;
    uint64_t file_offset;
    uint8_t *data;
} linux_map;

#define BSD_MAX_THREADS 64u
#define BSD_MAX_EVENTS 128u
#define BSD_LDT_ENTRIES 512u
#define BSD_MAX_SEMAPHORES 64u
#define BSD_THREAD_READY 1u
#define BSD_THREAD_WAITING 2u

/* One FreeBSD thread; the registers of the running one are in the emulator. */
typedef struct freebsd_thread {
    uint8_t state;       /* 0 = free, or BSD_THREAD_* */
    uint8_t retry;       /* a wake-up makes the call again */
    uint8_t retrying;    /* and this is that second time: the deadline stays */
    uint8_t in_signal;
    uint8_t awake;       /* thr_wake came before thr_suspend */
    uint8_t plain_error; /* NetBSD's clock_nanosleep: the error is the result, without the carry flag */
    union {
        uint64_t departed;   /* NetBSD _lwp_wait: which thread departed */
        uint64_t fifo_fd;    /* Linux: reserved descriptor while open waits for the other end */
    };
    uint32_t tid;
    uint32_t late;       /* the error when the deadline passes */
    uint64_t channel, deadline, retry_ip;
    uint64_t sigmask, pending, alt_stack, alt_size;
    xxemul_mode mode;
    /* Preserve the original x86 and ARM offsets in Linux snapshots.
     * Each process uses just one of these register sets. */
    union {
        struct {
            xxemul_x86_state x86;
            uint8_t x87_raw[8][10];
            double x87_stack[8];
            uint64_t x87_int[8];
            uint8_t x87_is_int[8];
            uint16_t x87_tags, x87_control, x87_status;
            uint8_t x87_depth, x87_top;
            uint32_t mxcsr;
            uint64_t fs_base, gs_base;
            xxemul_arm_state arm;
        };
        struct {
            xxemul_ppc_state ppc;
            uint64_t ppc_vsr[64][2];
            uint32_t ppc_fpscr;
        };
        xxemul_riscv_state riscv;
        struct {
            union {
                xxemul_mips_state mips;
                xxemul_mips64_state mips64;
            };
            union {
                uint32_t mips_fpr[32];
                uint64_t mips64_fpr[32];
            };
            uint64_t mips_thread_pointer, mips_sigmask_high;
            uint32_t mips_fcsr;
            uint8_t mips_fcc;
        };
    };
    uint64_t arm_pointer;
    uint8_t arm_pointer_valid;
    uint8_t mask_saved;      /* NetBSD's sigsuspend: the handler returns to saved_mask */
    uint64_t saved_mask;
    uint64_t context_link;   /* NetBSD: uc_link of the context this thread runs in */
    uint64_t lwpctl;         /* NetBSD: two words that tell the program about this thread, or 0 */
    uint64_t final_deadline; /* of a wait for files, which looks again until then */
    uint64_t sigwait;        /* the signals (1 << number) it waits for in sigwait */
    uint64_t remain_at;      /* where an interrupted nanosleep says what was left, or 0 */
    int remain_wide;         /* and in which layout (wide_time) */
    uint64_t clear_tid;      /* Linux: the word that becomes 0 when the thread ends, or 0 */
    uint64_t tls_base[3];    /* Linux on i386 */
} freebsd_thread;

typedef struct freebsd_event {
    int used, kq, triggered, reported;
    int16_t filter;
    uint16_t flags;
    uint64_t ident, pointer, data, period, reported_data;
} freebsd_event;

typedef struct bsd_family bsd_family;

struct xxemul_linux_process {
    xxemul *emulator;
    /* NetBSD, OpenBSD: the processes that come from one fork (xxemul_bsd_processes.inc). */
    bsd_family *family;
    xxemul_linux_process *vfork_child;  /* it uses this one's memory: wait until it has its own */
    xxemul_linux_process *vfork_parent; /* whose memory this one uses */
    uint32_t pid, parent, group, session;
    int parked;               /* every thread waits; what the processor holds is of no use */
    int tried;                /* waits for a key that was not there in this run */
    int end_signal;           /* the signal that ended it */
    int reaper;               /* FreeBSD: orphans among its descendants become its children */
    unsigned stopped;         /* Linux: the signal that stopped it, 0 while it goes on */
    unsigned stop_report;     /* for its parent's wait: 1 it has stopped, 2 it goes on again */
    uint64_t park_until, seen_changes;
    int is_64;
    int big_endian;
    int freebsd;
    int netbsd;               /* with freebsd: the shared code, but NetBSD's calls and structures */
    int openbsd;              /* the same for OpenBSD */
    int tux;                  /* the same for Linux (xxemul_linux_processes.inc) */
    int wide_time;            /* Linux, 32 bits: this call has times of 64 bits */
    unsigned bsd_umask;       /* creation mask xor 022, so a zero-filled process has the usual default */
    uint64_t freebsd_arguments[8];
    freebsd_thread threads[BSD_MAX_THREADS];
    freebsd_event events[BSD_MAX_EVENTS];
    unsigned thread_current, thread_slice;
    int thread_yield;
    uint32_t ldt_base[BSD_LDT_ENTRIES]; /* i386_set_ldt */
    uint8_t ldt_used[BSD_LDT_ENTRIES];
    uint32_t thread_next_tid;
    uint64_t bsd_time_skipped, bsd_calls, bsd_epoch, bsd_random;
    uint64_t bsd_pending;     /* signals (1 << number) for the program that every thread blocks */
    uint64_t bsd_alarm, bsd_alarm_period; /* NetBSD: when SIGALRM is due, or 0 */
    uint64_t lwpctl_page;
    struct { uint32_t used, value; } semaphores[BSD_MAX_SEMAPHORES]; /* NetBSD's _ksem_* */
    int legacy_stat;
    int console_blocked;      /* read(0) has to wait for the keyboard: repeat the call */
    int stat_terminal;        /* linux_stat_buffer describes the terminal */
    int stat_read_only;       /* linux_stat_buffer describes a read-only host file */
    int terminal_stored;      /* the guest has set console_termios */
    uint8_t console_termios[44];
    int argument_fault;
    int exited;
    int exit_code;
    int exec_fd;
    int exec_is_at;
    int exec_dirfd;
    uint64_t exec_flags;
    char exec_path[1024];
    char *exec_argv[LINUX_MAX_EXEC_STRINGS + 1u];
    char *exec_envp[LINUX_MAX_EXEC_STRINGS + 1u];
    size_t exec_argc;
    size_t exec_envc;
    uint8_t *exec_owned_image;
    size_t exec_owned_size;
    uint64_t next_map;
    uint64_t map_generation;
    uint64_t brk_base;
    uint64_t brk_current;
    uint64_t fs_base;
    uint64_t gs_base;
    uint64_t tls_base[3];
    char self_path[1024];
    char workdir[1024];
    uint8_t *self_data;
    size_t self_size;
    uint8_t auxv_data[17u * 2u * 8u];
    size_t auxv_size;
    linux_file *files;        /* LINUX_MAX_FILES of them, shared by a family */
    int fd_table[LINUX_MAX_FDS];
    uint8_t fd_cloexec[LINUX_MAX_FDS]; /* BSD: the descriptor flag; only NetBSD's and OpenBSD's execve keeps descriptors */
    linux_map maps[LINUX_MAX_MAPS];
    int map_limit; /* all used entries are below it */
    xxemul_linux_fast_memory *fast_memory;
    xxemul_linux_output_callback output;
    void *output_context;
    int syscall_stats_enabled;
    uint64_t syscall_total;
    uint64_t syscall_counts[512];
    uint32_t first_syscalls[32];
    size_t first_syscall_count;
    struct xxemul_fat *image;  /* FAT disk image mounted at image_prefix */
    int image_writable;
    char image_prefix[64];     /* guest path prefix, e.g. "/mnt/a" (no trailing slash) */
    char image_path[1024];     /* host path of the mounted image, for a save-state; empty when too long */
    xxemul_host_mounts mounts; /* host folders at "/mnt/x" */
    char root[1024];           /* host folder that is "/" for a FreeBSD program, or empty */
    char cwd[1024];            /* its current folder once it changed it (xxemul_freebsd_files.inc) */
    uint64_t interpreter;      /* where its dynamic linker is mapped, or 0 */
    int exec_successor;        /* created from an execve image (xxemul_linux_create_image) */
    /* Signal handling, enough for SIGIO async serial notification (amd64). */
    struct linux_sigaction {
        uint64_t handler;      /* SIG_DFL=0, SIG_IGN=1, else guest handler address */
        uint64_t flags;        /* sa_flags (SA_SIGINFO, SA_RESTORER, ...) */
        union { uint64_t restorer, mask_high; }; /* MIPS has a second mask word instead of a restorer. */
        uint64_t mask;         /* blocked-signal mask, round-tripped verbatim */
    } sigaction_table[LINUX_NSIG];
    int in_signal;             /* a handler frame is on the guest stack */
    int signal_return;         /* rt_sigreturn restored rax itself; skip linux_result */
};

/* FreeBSD, NetBSD or OpenBSD itself: not only its shared code. */
#define BSD_GUEST(process) ((process)->freebsd && !(process)->tux)
/* The numbers of the signals that Linux and the BSDs count differently. TTIN is 21 and TTOU 22 everywhere. */
#define TUX_MIPS(process) ((process)->emulator->arch == XXEMUL_ARCH_MIPS)
#define BSD_SIGSTOP(process) (TUX_MIPS(process) ? 23u : (process)->tux ? 19u : 17u)
#define BSD_SIGTSTP(process) (TUX_MIPS(process) ? 24u : (process)->tux ? 20u : 18u)
#define BSD_SIGCONT(process) (TUX_MIPS(process) ? 25u : (process)->tux ? 18u : 19u)
#define BSD_SIGCHLD(process) (TUX_MIPS(process) ? 18u : (process)->tux ? 17u : 20u)
#define BSD_SIGTTIN(process) (TUX_MIPS(process) ? 26u : 21u)
#define BSD_SIGTTOU(process) (TUX_MIPS(process) ? 27u : 22u)
#define BSD_SA_RESTART(process) ((process)->tux ? 0x10000000u : 2u)
/* A family of processes at a terminal where a person types. */
#define BSD_AT_TERMINAL(process) ((process)->freebsd && (process)->family != NULL && xxemul_console_interactive((process)->emulator))

/* Guest byte order applies to ELF headers, auxv, iovec and syscall structs. */
static uint64_t linux_load_value(const xxemul_linux_process *process, const uint8_t *data, unsigned width)
{
    uint64_t value = 0;
    unsigned index;
    for (index = 0; index < width; ++index) value |= (uint64_t)data[index] << (8u * (process->big_endian ? width - 1u - index : index));
    return value;
}

static void linux_put_value(const xxemul_linux_process *process, uint8_t *data, size_t offset, uint64_t value, unsigned width)
{
    unsigned index;
    for (index = 0; index < width; ++index) data[offset + index] = (uint8_t)(value >> (8u * (process->big_endian ? width - 1u - index : index)));
}

static uint64_t linux_align_up(uint64_t value, uint64_t alignment)
{
    return (value + alignment - 1u) & ~(alignment - 1u);
}

static uint64_t linux_error(unsigned number)
{
    return (uint64_t)-(int64_t)number;
}

static int linux_copy_string(char *target, size_t capacity, const char *source)
{
    size_t size;
    if (source == NULL) return 0;
    size = strlen(source);
    if (size >= capacity) return 0;
    memcpy(target, source, size + 1u);
    return 1;
}

static uint8_t *linux_read_file(const char *path, size_t *size)
{
    xx_io_device *io;
    int64_t length;
    uint8_t *data;
    io = xxemul_host_file_open(path, "rb");
    if (io == NULL) return NULL;
    length = xx_io_total_size(io);
    if (length < 0 || length > (int64_t)LINUX_MAX_FILE) {
        xx_io_close(io);
        return NULL;
    }
    data = (uint8_t *)malloc((size_t)length + 1u);
    if (data == NULL || xx_io_read(io, data, (size_t)length) != length) {
        free(data);
        xx_io_close(io);
        return NULL;
    }
    xx_io_close(io);
    *size = (size_t)length;
    return data;
}

static int linux_file_reserve(linux_file *file, size_t size)
{
    uint8_t *new_data;
    size_t capacity;
    if (size > LINUX_MAX_FILE) return 0;
    if (size <= file->capacity) {
        if (size > file->size) memset(file->data + file->size, 0, size - file->size);
        if (size > file->size) file->size = size;
        return 1;
    }
    capacity = file->capacity == 0 ? 4096u : file->capacity;
    while (capacity < size) {
        if (capacity > LINUX_MAX_FILE / 2u) {
            capacity = LINUX_MAX_FILE;
            break;
        }
        capacity *= 2u;
    }
    new_data = (uint8_t *)realloc(file->data, capacity);
    if (new_data == NULL) return 0;
    file->data = new_data;
    file->capacity = capacity;
    if (size > file->size) memset(file->data + file->size, 0, size - file->size);
    if (size > file->size) file->size = size;
    return 1;
}

static linux_file *linux_fd(xxemul_linux_process *process, int fd)
{
    int index;
    if (fd < 0 || fd >= LINUX_MAX_FDS) return NULL;
    index = process->fd_table[fd];
    if (index < 3 || index >= LINUX_MAX_FILES || !process->files[index].used) return NULL;
    return &process->files[index];
}

/* Host stdio stream (0..2) a descriptor refers to, or -1. */
static int linux_stdio(const xxemul_linux_process *process, int fd)
{
    if (fd < 0 || fd >= LINUX_MAX_FDS || process->fd_table[fd] < 0 || process->fd_table[fd] > 2) return -1;
    return process->fd_table[fd];
}

static int linux_lowest_free_fd(const xxemul_linux_process *process)
{
    int fd;
    for (fd = 0; fd < LINUX_MAX_FDS; ++fd) {
        if (process->fd_table[fd] < 0) return fd;
    }
    return -1;
}

static int linux_file_save(linux_file *file);
static void linux_file_changed(xxemul_linux_process *process, linux_file *file);
static xxemul_linux_process *bsd_member(const xxemul_linux_process *process, unsigned index);
static void bsd_pipe_end(xxemul_linux_process *process, linux_file *file);

static uint64_t bsd_local_io(xxemul_linux_process *process, linux_file *file, int writing, uint64_t address, uint64_t count, unsigned flags);
static uint64_t bsd_local_pair(xxemul_linux_process *process, const uint64_t *args);
static uint64_t bsd_socket_transfer(xxemul_linux_process *process, uint32_t number, const uint64_t *args);
static linux_file *bsd_pty_master(xxemul_linux_process *process, const char *path);
static uint64_t bsd_pty_open(xxemul_linux_process *process, const char *path, int nonblock, int cloexec);
static uint64_t bsd_local_ioctl(xxemul_linux_process *process, linux_file *file, uint32_t request, uint64_t arg);
static size_t bsd_local_available(const xxemul_linux_process *process, const linux_file *file);
static unsigned bsd_local_ready(const xxemul_linux_process *process, const linux_file *file);
static uint64_t tux_device_io(xxemul_linux_process *process, linux_file *file, int writing, uint64_t address, uint64_t count);
static unsigned tux_device_ready(xxemul_linux_process *process, const linux_file *file);
static uint64_t tux_next_timer(const xxemul_linux_process *process, uint64_t now);
static void tux_epoll_reset(xxemul_linux_process *process, const linux_file *file, unsigned events);
static void tux_notify_move(xxemul_linux_process *process, const char *from, const char *to, uint32_t dir);
static void tux_notify(xxemul_linux_process *process, const char *path, uint32_t mask, uint32_t cookie);

/* A description without descriptors stays alive while a shared mapping
 * writes through it or a pending exec image refers to it. */
static int linux_file_referenced(const xxemul_linux_process *process, int index)
{
    const xxemul_linux_process *self = process;
    int map;
    unsigned member = 0;
    do {
        if (process->exec_fd == index) return 1;
        for (map = 0; map < LINUX_MAX_MAPS; ++map) {
            if (process->maps[map].used && process->maps[map].shared && process->maps[map].fd == index) return 1;
        }
        process = bsd_member(self, member++);
    } while (process != NULL);
    return 0;
}

static void linux_file_reset(linux_file *file)
{
    linux_file_save(file);
    free(file->data);
    memset(file, 0, sizeof(*file));
}

static void linux_file_release(xxemul_linux_process *process, int index)
{
    linux_file *file = &process->files[index];
    if (file->refs > 0) --file->refs;
    if (file->refs > 0) return;
    if (process->tux) {
        tux_epoll_reset(process, file, 0); /* final close removes all interests */
        if (file->guest_path[0] && file->kind == BSD_REGULAR) tux_notify(process, file->guest_path, file->writable ? 8u : 16u, 0);
    }
    file->open = 0;
    if (file->pipe > 1 || BSD_LOCAL_FILE(file)) bsd_pipe_end(process, file);
    if (file->net_sock >= 0) { xxemul_net_close(process->emulator, file->net_sock); file->net_sock = -1; }
    if (!linux_file_referenced(process, index)) linux_file_reset(file);
}

/* Allocate the lowest free descriptor and a fresh description for it.
 * Closed descriptions are recycled once nothing refers to them. */
static int linux_new_fd(xxemul_linux_process *process)
{
    int index;
    int fd = linux_lowest_free_fd(process);
    if (fd < 0) return -1;
    for (index = 3; index < LINUX_MAX_FILES; ++index) {
        linux_file *file = &process->files[index];
        if (file->used && (file->refs > 0 || linux_file_referenced(process, index))) continue;
        if (file->used) linux_file_reset(file);
        file->used = 1;
        file->open = 1;
        file->refs = 1;
        file->comm_port = -1;
        file->net_sock = -1;
        file->async = 0;
        file->rx_idle = 1;
        file->status = 0;
        if (index >= LINUX_FILES_END(process)) process->files[0].size = (size_t)index + 1u;
        process->fd_table[fd] = index;
        process->fd_cloexec[fd] = 0;
        return fd;
    }
    return -1;
}

/* Undo linux_new_fd when open fails before the descriptor is returned. */
static uint64_t linux_open_failed(xxemul_linux_process *process, int fd, int error)
{
    linux_file *file = &process->files[process->fd_table[fd]];
    free(file->data);
    memset(file, 0, sizeof(*file));
    process->fd_table[fd] = -1;
    return linux_error((unsigned)error);
}

static uint64_t linux_close(xxemul_linux_process *process, int fd)
{
    int index;
    if (fd < 0 || fd >= LINUX_MAX_FDS || process->fd_table[fd] < 0) return linux_error(LINUX_EBADF);
    index = process->fd_table[fd];
    if (index < 3) {
        /* Closing the original stdio descriptors stays a no-op as before;
         * a dup'd copy of a stdio stream is simply dropped. */
        if (fd >= 3 || process->family) process->fd_table[fd] = -1;
        return 0;
    }
    if (!linux_file_save(&process->files[index])) return linux_error(LINUX_EIO);
    process->fd_table[fd] = -1;
    linux_file_release(process, index);
    return 0;
}

/* dup/dup2/dup3: the new descriptor shares the open file description. */
static uint64_t linux_dup(xxemul_linux_process *process, int old_fd, int new_fd, int mode, uint64_t flags)
{
    int index;
    if (old_fd < 0 || old_fd >= LINUX_MAX_FDS || process->fd_table[old_fd] < 0) return linux_error(LINUX_EBADF);
    index = process->fd_table[old_fd];
    if (mode == 0) {
        new_fd = linux_lowest_free_fd(process);
        if (new_fd < 0) return linux_error(LINUX_EMFILE);
    } else {
        if (mode == 3 && (flags & ~UINT64_C(0x80000)) != 0u) return linux_error(LINUX_EINVAL); /* only O_CLOEXEC */
        if (new_fd < 0 || new_fd >= LINUX_MAX_FDS) return linux_error(LINUX_EBADF);
        if (new_fd == old_fd) return mode == 3 ? linux_error(LINUX_EINVAL) : (uint64_t)new_fd;
        if (process->fd_table[new_fd] >= 3) {
            int previous = process->fd_table[new_fd];
            linux_file_save(&process->files[previous]); /* dup2 closes silently */
            process->fd_table[new_fd] = -1;
            linux_file_release(process, previous);
        }
    }
    process->fd_table[new_fd] = index;
    process->fd_cloexec[new_fd] = 0;
    if (index >= 3) ++process->files[index].refs;
    return (uint64_t)new_fd;
}

static int linux_file_save(linux_file *file)
{
    xx_io_device *io;
    if (file->image_backed) {
        xxemul_fat_file *ff = NULL;
        uint32_t put = 0;
        if (!file->dirty || !file->image) return 1;
        if (xxemul_fat_file_open(file->image, file->host_path,
                                 XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE | XXEMUL_FAT_O_TRUNC, &ff) != XXEMUL_FAT_OK)
            return 0;
        if (file->size && (xxemul_fat_file_write(ff, file->data, (uint32_t)file->size, &put) != XXEMUL_FAT_OK || put != file->size)) {
            xxemul_fat_file_close(ff);
            return 0;
        }
        xxemul_fat_file_close(ff);
        file->dirty = 0;
        return 1;
    }
    if (!file->dirty || file->host_path[0] == '\0') return 1;
    io = xxemul_host_file_open(file->host_path, "wb");
    if (io == NULL) return 0;
    if (file->size && xx_io_write(io, file->data, file->size) != (ssize_t)file->size) {
        xx_io_close(io);
        return 0;
    }
    if (xx_io_close(io) != 0) return 0;
    if (file->modified) (void)xxemul_host_file_modified(file->host_path, &file->modified, 1);
    file->dirty = 0;
    return 1;
}

static linux_map *linux_find_map(xxemul_linux_process *process, uint64_t address)
{
    int index;
    linux_map *best = NULL;
    if (!process->map_generation) return NULL; /* nothing was ever mapped: every access comes here */
    for (index = 0; index < process->map_limit; ++index) {
        linux_map *map = &process->maps[index];
        if (map->used && address >= map->base && address - map->base < map->size && (best == NULL || map->generation > best->generation)) best = map;
    }
    return best;
}

static void linux_forget_fast_memory(xxemul_linux_process *process)
{
    size_t index;
    if (process->fast_memory == NULL) return;
    memset(process->fast_memory, 0, sizeof(*process->fast_memory));
    for (index = 0; index < XXEMUL_LINUX_FAST_PAGES; ++index) process->fast_memory->page[index].tag = 1u; /* no page starts there */
}

xxemul_linux_fast_memory *xxemul_linux_fast_memory_get(xxemul_linux_process *process)
{
    if (process->fast_memory == NULL) {
        process->fast_memory = (xxemul_linux_fast_memory *)malloc(sizeof(*process->fast_memory));
        linux_forget_fast_memory(process);
    }
    return process->fast_memory;
}

/* The addresses around address, up to 4 GB of them, that the same mapping (or
 * the loaded image) answers, and the host address of the first. Holds until
 * the next system call. A shared file mapping has to be written the general way. */
int xxemul_linux_fast_range(xxemul_linux_process *process, uint64_t address, uint64_t *low, uint64_t *high, uint8_t **data, int *writable)
{
    const xxemul *emulator = process->emulator;
    const linux_map *best = linux_find_map(process, address);
    int index;

    *low = emulator->region_address;
    *high = emulator->region_address + emulator->region_size;
    if (best != NULL) {
        *low = best->base;
        *high = best->base + best->size;
    }
    if (address < *low || address >= *high) return 0;
    if (process->map_generation) {
        for (index = 0; index < process->map_limit; ++index) {
            const linux_map *map = &process->maps[index];
            if (!map->used || map == best) continue;
            if (address < map->base) {
                if (map->base < *high) *high = map->base;
            } else if (address - map->base >= map->size) {
                if (map->base + map->size > *low) *low = map->base + map->size;
            } else {
                /* An older mapping below the one in effect. */
                if (map->base > *low) *low = map->base;
                if (map->base + map->size < *high) *high = map->base + map->size;
            }
        }
    }
    *data = best != NULL ? best->data + (size_t)(*low - best->base) : emulator->region_data + (size_t)(*low - emulator->region_address);
    *writable = best == NULL || !best->shared || best->fd < 3;
    return 1;
}

static int linux_map_transfer(xxemul_linux_process *process, uint64_t address, void *buffer, size_t size, int write)
{
    uint8_t *bytes = (uint8_t *)buffer;
    size_t completed = 0;
    linux_map *map;
    if (size == 0) return 1;
    map = linux_find_map(process, address);
    if (map == NULL) return 0;
    while (completed < size) {
        size_t offset;
        size_t chunk;
        map = linux_find_map(process, address + completed);
        if (map == NULL) return -1;
        offset = (size_t)(address + completed - map->base);
        chunk = size - completed;
        if (chunk > (size_t)map->size - offset) chunk = (size_t)map->size - offset;
        if (write) {
            int i;
            if (map->shared && map->fd >= 3 && map->fd < LINUX_MAX_FILES) {
                unsigned member = 0;
                xxemul_linux_process *user = process;
                /* map->fd is a files[] description index, valid after close */
                linux_file *file = process->files[map->fd].used ? &process->files[map->fd] : NULL;
                uint64_t file_offset = map->file_offset + offset;
                if (file == NULL || file_offset > LINUX_MAX_FILE || chunk > LINUX_MAX_FILE - file_offset || !linux_file_reserve(file, (size_t)file_offset + chunk))
                    return -1;
                memcpy(file->data + file_offset, bytes + completed, chunk);
                file->dirty = file->host_path[0] != '\0';
                linux_file_changed(process, file);
                do for (i = 0; i < LINUX_MAX_MAPS; ++i) {
                    linux_map *alias = &user->maps[i];
                    uint64_t begin = file_offset > alias->file_offset ? file_offset : alias->file_offset;
                    uint64_t end = file_offset + chunk;
                    if (!alias->used || !alias->shared || alias == map || alias->fd != map->fd) continue;
                    if (end > alias->file_offset + alias->size) end = alias->file_offset + alias->size;
                    if (end > begin) memcpy(alias->data + begin - alias->file_offset, file->data + begin, (size_t)(end - begin));
                } while ((user = bsd_member(process, member++)) != NULL);
            }
            memcpy(map->data + offset, bytes + completed, chunk);
        } else {
            memcpy(bytes + completed, map->data + offset, chunk);
        }
        completed += chunk;
    }
    return 1;
}

int xxemul_linux_mapping_read(xxemul_linux_process *process, uint64_t address, void *buffer, size_t size)
{
    if (process == NULL || (buffer == NULL && size != 0)) return -1;
    return linux_map_transfer(process, address, buffer, size, 0);
}

int xxemul_linux_mapping_write(xxemul_linux_process *process, uint64_t address, const void *buffer, size_t size)
{
    if (process == NULL || (buffer == NULL && size != 0)) return -1;
    return linux_map_transfer(process, address, (void *)buffer, size, 1);
}

static int linux_guest_read(xxemul_linux_process *process, uint64_t address, void *buffer, size_t size)
{
    int mapped = xxemul_linux_mapping_read(process, address, buffer, size);
    return mapped == 1 || (mapped == 0 && xxemul_read_memory(process->emulator, address, buffer, size) == XXEMUL_STATUS_OK);
}

static int linux_guest_write(xxemul_linux_process *process, uint64_t address, const void *buffer, size_t size)
{
    int mapped = xxemul_linux_mapping_write(process, address, buffer, size);
    return mapped == 1 || (mapped == 0 && xxemul_write_memory(process->emulator, address, buffer, size) == XXEMUL_STATUS_OK);
}

static int linux_guest_value(xxemul_linux_process *process, uint64_t address, unsigned width, uint64_t *value)
{
    uint8_t data[8];
    *value = 0;
    if (width > sizeof(data) || !linux_guest_read(process, address, data, width)) return 0;
    *value = linux_load_value(process, data, width);
    return 1;
}

static int linux_guest_store(xxemul_linux_process *process, uint64_t address, unsigned width, uint64_t value)
{
    uint8_t data[8];
    if (width > sizeof(data)) return 0;
    linux_put_value(process, data, 0, value, width);
    return linux_guest_write(process, address, data, width);
}

static int linux_guest_string(xxemul_linux_process *process, uint64_t address, char *buffer, size_t capacity)
{
    size_t index;
    if (address == 0 || capacity == 0) return 0;
    for (index = 0; index + 1u < capacity; ++index) {
        if (!linux_guest_read(process, address + index, buffer + index, 1u)) return 0;
        if (buffer[index] == '\0') return 1;
    }
    buffer[capacity - 1u] = '\0';
    return 0;
}

static int linux_phdr_info(const xxemul_linux_process *process, uint64_t *address, uint64_t *entry_size,
                           uint64_t *count, uint64_t *load_bias, const uint8_t **stack_copy)
{
    const uint8_t *image = process->self_data;
    size_t size = process->self_size;
    uint64_t offset;
    uint64_t index;
    int has_dynamic = 0, has_interp = 0, has_load = 0;
    *stack_copy = NULL;
    if (size < (process->is_64 ? 64u : 52u) || memcmp(image, "\177ELF", 4u) != 0) return 0;
    offset = process->is_64 ? linux_load_value(process, image + 32, 8u) : linux_load_value(process, image + 28, 4u);
    *entry_size = linux_load_value(process, image + (process->is_64 ? 54 : 42), 2u);
    *count = linux_load_value(process, image + (process->is_64 ? 56 : 44), 2u);
    if (*entry_size < (process->is_64 ? 56u : 32u) || *count > 256u || offset > size || *count > (size - (size_t)offset) / *entry_size) return 0;
    *load_bias = 0;
    if (linux_load_value(process, image + 16u, 2u) == 3u) {
        const xxemul_elf_shared_info *primary = xxemul_elf_primary_get_info(process->emulator);
        if (primary) *load_bias = primary->load_bias;
        else {
            uint64_t low = UINT64_MAX;
            /* A shared_create caller may attach a Linux context without
             * registering the module as the primary image. Its arena starts
             * at the page-aligned lowest nonempty PT_LOAD virtual address. */
            for (index = 0; index < *count; ++index) {
                const uint8_t *ph = image + offset + index * *entry_size;
                uint64_t memory_size = linux_load_value(process, ph + (process->is_64 ? 40u : 20u), process->is_64 ? 8u : 4u);
                uint64_t virtual_address = linux_load_value(process, ph + (process->is_64 ? 16u : 8u), process->is_64 ? 8u : 4u);
                if (linux_load_value(process, ph, 4u) == 1u && memory_size && virtual_address < low) low = virtual_address;
            }
            if (low == UINT64_MAX) return 0;
            low &= ~(LINUX_PAGE - 1u);
            if (process->emulator->region_address < low) return 0;
            *load_bias = process->emulator->region_address - low;
        }
    }
    for (index = 0; index < *count; ++index) {
        const uint8_t *ph = image + offset + index * *entry_size;
        uint64_t file_offset = process->is_64 ? linux_load_value(process, ph + 8, 8u) : linux_load_value(process, ph + 4, 4u);
        uint64_t virtual_address = process->is_64 ? linux_load_value(process, ph + 16, 8u) : linux_load_value(process, ph + 8, 4u);
        uint64_t file_size = process->is_64 ? linux_load_value(process, ph + 32, 8u) : linux_load_value(process, ph + 16, 4u);
        uint64_t type = linux_load_value(process, ph, 4u);
        if (type == 2u) has_dynamic = 1; /* PT_DYNAMIC */
        if (type == 3u) has_interp = 1; /* PT_INTERP */
        if (type != 1u) continue;
        if (file_size) has_load = 1;
        if (offset >= file_offset && offset - file_offset <= file_size &&
            *count * *entry_size <= file_size - (offset - file_offset)) {
            uint64_t relative = offset - file_offset;
            if (virtual_address > UINT64_MAX - relative || virtual_address + relative > UINT64_MAX - *load_bias) return 0;
            *address = *load_bias + virtual_address + relative;
            return 1;
        }
    }
    /* Custom linker scripts can omit FILEHDR and PHDRS from every
     * PT_LOAD. Supply an aligned copy for AT_PHDR without changing the
     * mapped code or pretending that a file offset is a guest address. */
    if (!has_load || has_interp || *entry_size != (process->is_64 ? 56u : 32u)) return 0;
    /* The ELF loader has already resolved the supported ET_DYN
     * images. Static ET_EXEC needs no dynamic table. */
    if (has_dynamic) {
        if (linux_load_value(process, image + 16u, 2u) != 3u) return 0;
    } else if (linux_load_value(process, image + 16u, 2u) != 2u) return 0;
    *stack_copy = image + offset;
    return 1;
}

static int openbsd_start(xxemul_linux_process *process, uint64_t load_bias);

/* Keep the kernel's rt_sigreturn instructions in the unused space
 * above argv. A handler can run on a separately mapped thread stack,
 * outside the flat region from which the interpreter fetches code. */
static uint64_t linux_sigreturn_trampoline(const xxemul_linux_process *process)
{
    const xxemul *e = process->emulator;
    return (e->region_address + e->region_size - 16u) & ~UINT64_C(15);
}

static int linux_initial_stack(xxemul_linux_process *process, int argc, const char *const *argv, int envc, const char *const *envp)
{
    static const uint64_t linux_aux_types[] = {3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 16, 17, 23, 25, 31, 0};
    static const uint64_t freebsd_aux_types[] = {3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 16, 17, 19, 23, 0};
    /* The same with AT_HWCAP for AT_FLAGS, which is zero: 32-bit ARM programs ask for VFP there. */
    static const uint64_t freebsd_arm_aux_types[] = {3, 4, 5, 6, 7, 25, 9, 11, 12, 13, 14, 15, 16, 17, 19, 23, 0};
    /* AT_NULL is there several times: the table has one length. */
    static const uint64_t netbsd_aux_types[] = {3, 4, 5, 6, 7, 8, 9, 2000, 2001, 2002, 2003, 13, 2014, 0, 0, 0, 0};
    static const uint64_t openbsd_aux_types[] = {3, 4, 5, 6, 7, 8, 9, 2000, 2001, 2002, 2003, 0, 0, 0, 0, 0, 0};
    const uint32_t arm32_hwcap = UINT32_C(0x6e0d6); /* half, Thumb, fast multiply, VFP, EDSP, VFPv3, VFPv3-D16, TLS, IDIV */
    const uint32_t arm64_hwcap = 3u; /* FP, ASIMD */
    const int freebsd_arm32 = BSD_GUEST(process) && !process->is_64 && process->emulator->arch == XXEMUL_ARCH_ARM;
    const uint64_t *aux_types = process->netbsd ? netbsd_aux_types : process->openbsd ? openbsd_aux_types :
                                freebsd_arm32 ? freebsd_arm_aux_types : BSD_GUEST(process) ? freebsd_aux_types : linux_aux_types;
    const size_t aux_count = sizeof(linux_aux_types) / sizeof(linux_aux_types[0]);
    uint64_t aux_values[sizeof(linux_aux_types) / sizeof(linux_aux_types[0])] = {0};
    uint64_t arg_address[LINUX_MAX_EXEC_STRINGS];
    uint64_t env_address[LINUX_MAX_EXEC_STRINGS];
    uint64_t stack_top = process->emulator->region_address + process->emulator->region_size;
    uint64_t cursor = (stack_top - 0x100u) & ~UINT64_C(15);
    uint64_t low = stack_top - 1024u * 1024u;
    uint64_t phdr, phent, phnum, random_address, execfn_address, sp, entry, load_bias;
    const uint8_t *phdr_copy;
    uint8_t random_bytes[16];
    unsigned width = process->is_64 ? 8u : 4u;
    int index;
    size_t i;
    if (argc < 0 || argc > (int)LINUX_MAX_EXEC_STRINGS || envc < 0 || envc > (int)LINUX_MAX_EXEC_STRINGS || (argc > 0 && argv == NULL) || (envc > 0 && envp == NULL) ||
        !linux_phdr_info(process, &phdr, &phent, &phnum, &load_bias, &phdr_copy))
        return 0;
    if (process->tux && (TUX_MIPS(process) || process->emulator->arch == XXEMUL_ARCH_RISCV)) {
        const uint64_t code = linux_sigreturn_trampoline(process);
        /* li v0,4193/5211; syscall or li a7,139; ecall */
        const uint32_t load = TUX_MIPS(process) ? UINT32_C(0x24020000) | (process->is_64 ? 5211u : 4193u) : UINT32_C(0x08b00893);
        if (!linux_guest_store(process, code, 4, load) || !linux_guest_store(process, code + 4u, 4, TUX_MIPS(process) ? 12u : 115u)) return 0;
    }
    if (phdr_copy) {
        size_t length = (size_t)(phent * phnum);
        if (cursor < low + length) return 0;
        phdr = (cursor - length) & ~UINT64_C(15);
        if (phdr < low || !linux_guest_write(process, phdr, phdr_copy, length)) return 0;
        cursor = phdr;
    }
    /* The stack grows downward. Copy the last string first so that argv
     * and then envp occupy consecutive bytes in vector order. Only the
     * pointer tables, not each individual string, need word alignment. */
    for (index = argc + envc; index > 0; --index) {
        int position = index - 1;
        const char *value = position < argc ? argv[position] : envp[position - argc];
        size_t length;
        if (value == NULL) return 0;
        length = strlen(value) + 1u;
        if (length > 32768u || cursor < low + length) return 0;
        cursor -= length;
        if (!linux_guest_write(process, cursor, value, length)) return 0;
        if (position < argc) arg_address[position] = cursor;
        else env_address[position - argc] = cursor;
    }
    {
        size_t length = strlen(process->self_path) + 1u;
        if (cursor < low + length) return 0;
        cursor = (cursor - length) & ~((uint64_t)width - 1u);
        if (!linux_guest_write(process, cursor, process->self_path, length)) return 0;
        execfn_address = cursor;
    }
    if (cursor < low + sizeof(random_bytes)) return 0;
    random_address = (cursor - sizeof(random_bytes)) & ~UINT64_C(15);
    memset(random_bytes, 0x5a, sizeof(random_bytes));
    if (!linux_guest_write(process, random_address, random_bytes, sizeof(random_bytes))) return 0;
    /* Preserve the Thumb entry bit in AT_ENTRY even though the CPU keeps an
     * aligned PC and records its instruction set separately. */
    entry = linux_load_value(process, process->self_data + 24u, width);
    if (entry) {
        if (entry > UINT64_MAX - load_bias) return 0;
        entry += load_bias;
    }
    aux_values[0] = phdr;
    aux_values[1] = phent;
    aux_values[2] = phnum;
    aux_values[3] = LINUX_PAGE;
    aux_values[6] = entry;
    if (process->interpreter) aux_values[4] = process->interpreter; /* AT_BASE */
    else if (process->openbsd) aux_values[4] = load_bias; /* a static program relocates itself with it */
    if (process->netbsd) {
        aux_values[7] = aux_values[8] = aux_values[9] = aux_values[10] = 1000u; /* user and group */
        aux_values[11] = stack_top;      /* AT_STACKBASE */
        aux_values[12] = execfn_address; /* AT_SUN_EXECNAME */
    } else if (process->openbsd) {
        aux_values[7] = aux_values[8] = aux_values[9] = aux_values[10] = 1000u;
    } else if (BSD_GUEST(process)) {
        if (freebsd_arm32) aux_values[5] = arm32_hwcap;
        aux_values[11] = execfn_address; /* AT_EXECPATH */
        aux_values[12] = random_address; /* AT_CANARY */
        aux_values[13] = sizeof(random_bytes);
        aux_values[14] = 1; /* AT_NCPUS */
        aux_values[15] = 3; /* AT_STACKPROT: read/write */
    } else {
        /* Linux AT_HWCAP describes the guest CPU. Both x86 ABIs use CPUID(1).EDX. */
        if (process->emulator->arch == XXEMUL_ARCH_X86) aux_values[11] = XXEMUL_X86_CPUID_1_EDX;
        else if (process->emulator->arch == XXEMUL_ARCH_ARM) aux_values[11] = process->is_64 ? arm64_hwcap : arm32_hwcap;
        aux_values[12] = 100u;
        aux_values[14] = random_address;
        aux_values[15] = execfn_address;
    }
    i = 1u + (size_t)argc + 1u + (size_t)envc + 1u + 2u * aux_count;
    if (random_address < low + i * width) return 0;
    sp = (random_address - i * width) & ~UINT64_C(15);
    if (sp < low) return 0;
    cursor = sp;
    if (!linux_guest_store(process, cursor, width, (uint64_t)argc)) return 0;
    cursor += width;
    for (index = 0; index < argc; ++index, cursor += width)
        if (!linux_guest_store(process, cursor, width, arg_address[index])) return 0;
    if (!linux_guest_store(process, cursor, width, 0)) return 0;
    cursor += width;
    for (index = 0; index < envc; ++index, cursor += width)
        if (!linux_guest_store(process, cursor, width, env_address[index])) return 0;
    if (!linux_guest_store(process, cursor, width, 0)) return 0;
    cursor += width;
    process->auxv_size = aux_count * 2u * width;
    for (i = 0; i < aux_count; ++i) {
        if (!linux_guest_store(process, cursor, width, aux_types[i]) || !linux_guest_store(process, cursor + width, width, aux_values[i])) return 0;
        linux_put_value(process, process->auxv_data, i * 2u * width, aux_types[i], width);
        linux_put_value(process, process->auxv_data, (i * 2u + 1u) * width, aux_values[i], width);
        cursor += 2u * width;
    }
    if (process->emulator->arch == XXEMUL_ARCH_X86) {
        process->emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
        if (process->openbsd && !openbsd_start(process, load_bias)) return 0;
        if (process->netbsd || process->openbsd) { /* EBX: struct ps_strings; EDX: a function for atexit, or 0 */
            const uint64_t strings = stack_top - 0xc0u;
            if (!linux_guest_store(process, strings, width, sp + width) || !linux_guest_store(process, strings + width, 4u, (uint64_t)argc) ||
                !linux_guest_store(process, strings + 2u * width, width, sp + (2u + (uint64_t)argc) * width) || !linux_guest_store(process, strings + 3u * width, 4u, (uint64_t)envc))
                return 0;
            process->emulator->x86.gpr[XXEMUL_X86_RBX] = strings;
            process->emulator->x86.gpr[XXEMUL_X86_RDX] = 0;
        } else if (BSD_GUEST(process) && process->is_64) {
            /* As in exec_setregs(): the entry point is entered like a called
             * function, so RSP + 8 is a multiple of 16. */
            process->emulator->x86.gpr[XXEMUL_X86_RSP] = sp - 8u;
            process->emulator->x86.gpr[XXEMUL_X86_RDI] = sp;
        }
        process->emulator->x86.segment[XXEMUL_X86_CS] = process->is_64 ? 0x33u : 0x23u;
        process->emulator->x86.segment[XXEMUL_X86_SS] = 0x2bu;
        process->emulator->x86.segment[XXEMUL_X86_DS] = 0x2bu;
        process->emulator->x86.segment[XXEMUL_X86_ES] = 0x2bu;
    } else if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        process->emulator->arm.sp = sp;
        /* FreeBSD arm64 passes the initial vector in X0 and the entry in LR. */
        process->emulator->arm.gpr[0] = BSD_GUEST(process) && process->is_64 ? sp : 0;
        if (BSD_GUEST(process)) {
            xxemul *cpu = process->emulator;
            if (process->is_64) cpu->arm.gpr[30] = cpu->arm.pc;
            else {
                cpu->arm.gpr[14] = cpu->arm.pc | (cpu->mode == XXEMUL_MODE_ARM_T32 ? 1u : 0u);
                cpu->arm.pstate = (cpu->arm.pstate & ~UINT32_C(31)) | UINT32_C(16);
            }
        }
    } else if (process->emulator->arch == XXEMUL_ARCH_PPC) {
        process->emulator->ppc.gpr[1] = sp;
    } else if (process->emulator->arch == XXEMUL_ARCH_RISCV) {
        process->emulator->riscv.x[2] = sp;
    } else if (process->emulator->arch == XXEMUL_ARCH_SPARC) {
        /* The words of a window lie between the stack pointer and the arguments; in 64 bits it is biased. */
        process->emulator->sparc.r[14] = process->is_64 ? sp - 128 - 2047 : sp - 64;
    } else if (process->is_64) {
        process->emulator->mips64.gpr[29] = sp;
        process->emulator->mips64.gpr[2] = 0;
    } else {
        process->emulator->mips.gpr[29] = (uint32_t)sp;
        process->emulator->mips.gpr[2] = 0;
    }
    return 1;
}

static xxemul_linux_process *linux_new_process(xxemul *emulator, const char *guest_executable_path, const char *working_directory)
{
    xxemul_linux_process *process;
    if (emulator == NULL || guest_executable_path == NULL || working_directory == NULL ||
        !((emulator->arch == XXEMUL_ARCH_X86 && (emulator->mode == XXEMUL_MODE_X86_32 || emulator->mode == XXEMUL_MODE_X86_64)) ||
          (emulator->arch == XXEMUL_ARCH_ARM &&
           (emulator->mode == XXEMUL_MODE_ARM_A32 || emulator->mode == XXEMUL_MODE_ARM_T32 || emulator->mode == XXEMUL_MODE_ARM_A64)) ||
          (emulator->arch == XXEMUL_ARCH_PPC && (emulator->mode == XXEMUL_MODE_PPC32_BE || emulator->mode == XXEMUL_MODE_PPC32_LE ||
                                                 emulator->mode == XXEMUL_MODE_PPC64_BE || emulator->mode == XXEMUL_MODE_PPC64_LE)) ||
          emulator->arch == XXEMUL_ARCH_RISCV || emulator->arch == XXEMUL_ARCH_SPARC ||
          (emulator->arch == XXEMUL_ARCH_MIPS && (emulator->mode == XXEMUL_MODE_MIPS32 || emulator->mode == XXEMUL_MODE_MIPS32_BE ||
                                                  emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE))))
        return NULL;
    process = (xxemul_linux_process *)calloc(1u, sizeof(*process));
    if (process == NULL) return NULL;
    process->emulator = emulator;
    process->is_64 =
        emulator->mode == XXEMUL_MODE_X86_64 || emulator->mode == XXEMUL_MODE_ARM_A64 || emulator->mode == XXEMUL_MODE_PPC64_BE ||
        emulator->mode == XXEMUL_MODE_PPC64_LE || emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ||
        emulator->mode == XXEMUL_MODE_RISCV64 || emulator->mode == XXEMUL_MODE_SPARC64;
    process->big_endian = emulator->mode == XXEMUL_MODE_PPC32_BE || emulator->mode == XXEMUL_MODE_PPC64_BE ||
                          emulator->mode == XXEMUL_MODE_MIPS32_BE || emulator->mode == XXEMUL_MODE_MIPS64_BE || emulator->arch == XXEMUL_ARCH_SPARC;
    process->next_map = process->is_64 ? UINT64_C(0x100000000) : UINT64_C(0x10000000);
    process->exec_fd = -1;
    process->files = (linux_file *)calloc(LINUX_MAX_FILES, sizeof(*process->files));
    if (process->files == NULL) goto failed;
    process->files[0].size = 3u;
    {
        int fd;
        for (fd = 0; fd < LINUX_MAX_FDS; ++fd) process->fd_table[fd] = fd < 3 ? fd : -1;
    }
#if defined(_MSC_VER)
    {
        size_t value_size = 0u;
        process->syscall_stats_enabled = getenv_s(&value_size, NULL, 0u, "XXEMUL_LINUX_SYSCALL_STATS") == 0 && value_size != 0u;
    }
#else
    process->syscall_stats_enabled = getenv("XXEMUL_LINUX_SYSCALL_STATS") != NULL;
#endif
    if (!linux_copy_string(process->self_path, sizeof(process->self_path), guest_executable_path) ||
        !linux_copy_string(process->workdir, sizeof(process->workdir), working_directory) ||
        (emulator->linux_root && !linux_copy_string(process->root, sizeof(process->root), emulator->linux_root)))
        goto failed;
#if defined(_WIN32)
    if (!xxemul_host_path_upgrade(process->workdir, sizeof(process->workdir)) ||
        !xxemul_host_path_upgrade(process->root, sizeof(process->root)))
        goto failed;
#endif
    return process;
failed:
    xxemul_linux_destroy(process);
    return NULL;
}

/* Select the guest kernel ABI from the actual ELF, never the host OS.
 * FreeBSD support is deliberately limited to static x86 and ARM images;
 * historical EI_PAD branding must not accidentally execute Linux syscalls. */
static int elf_process_abi(xxemul_linux_process *process)
{
    const uint8_t *image = process->self_data;
    size_t size = process->self_size;
    uint64_t phoff, count, entry_size, index;
    if (size < 52u || memcmp(image, "\177ELF", 4) || (image[4] != 1 && image[4] != 2)) return 0;
    if (xxemul_elf_netbsd(image, size)) { /* only x86: other processors number the calls elsewhere */
        process->freebsd = process->netbsd = process->emulator->arch == XXEMUL_ARCH_X86;
        return process->netbsd;
    }
    if (xxemul_elf_openbsd(image, size)) {
        process->freebsd = process->openbsd = process->emulator->arch == XXEMUL_ARCH_X86;
        return process->openbsd;
    }
    if (xxemul_elf_freebsd_dynamic(image, size)) {
        process->freebsd = 1;
        return 1;
    }
    if (image[7] == 0 && !memcmp(image + 8, "FreeBSD", 7)) return 0;
    if (image[7] == 0 || image[7] == 3 ||
        (image[7] == 97 && image[4] == 1 && image[5] == 1 && process->emulator->arch == XXEMUL_ARCH_ARM && !process->is_64)) { /* ELFOSABI_ARM */
        process->tux = process->freebsd = TUX_MIPS(process) || process->emulator->arch == XXEMUL_ARCH_PPC ||
            process->emulator->arch == XXEMUL_ARCH_RISCV ||
            (image[5] == 1 && (process->emulator->arch == XXEMUL_ARCH_X86 || process->emulator->arch == XXEMUL_ARCH_ARM));
        return 1;
    }
    int wide = process->is_64;
    int arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    uint64_t file_type = linux_load_value(process, image + 16, 2);
    int pie = file_type == 3;
    int dynamic = 0;
    if (image[7] != 9 || image[4] != (wide ? 2 : 1) || image[5] != 1 || size < (wide ? 64u : 52u) ||
        (!arm && process->emulator->arch != XXEMUL_ARCH_X86) || (file_type != 2 && !pie) ||
        linux_load_value(process, image + 18, 2) != (arm ? (wide ? 183u : 40u) : (wide ? 62u : 3u)) ||
        (arm && !wide && image[39] != 5))
        return 0;
    phoff = linux_load_value(process, image + (wide ? 32 : 28), wide ? 8 : 4);
    entry_size = linux_load_value(process, image + (wide ? 54 : 42), 2);
    count = linux_load_value(process, image + (wide ? 56 : 44), 2);
    if (!count || count > 256 || entry_size != (wide ? 56u : 32u) || phoff > size || count > (size - (size_t)phoff) / entry_size) return 0;
    for (index = 0; index < count; ++index) {
        uint64_t type = linux_load_value(process, image + phoff + index * entry_size, 4);
        if (type == 3) return 0; /* PT_INTERP */
        if (type == 2) dynamic = 1;
    }
    /* The primary loader only admits self-contained FreeBSD DF_1_PIE
     * programs. A shared library has no FreeBSD process entry. */
    if (dynamic != pie || (pie && xxemul_elf_primary_get_info(process->emulator))) return 0;
    process->freebsd = 1;
    return 1;
}

static int bsd_family_new(xxemul_linux_process *process);
static int linux_host_path(xxemul_linux_process *process, const char *guest, char *host, size_t capacity);
static int freebsd_host_path(const xxemul_linux_process *process, const char *guest, char *host, size_t capacity);
static uint64_t linux_mmap(xxemul_linux_process *process, uint64_t address, uint64_t length, uint64_t flags, int fd, uint64_t offset);

/* Map the dynamic linker of a FreeBSD program and start in it. It maps and
 * relocates the libraries and the program itself. */
static int freebsd_map_interpreter(xxemul_linux_process *process)
{
    const char *names[2] = {"/libexec/ld-elf.so.1", NULL};
    char asked[256];
    const int wide = process->is_64;
    const unsigned width = wide ? 8u : 4u, entry_size = wide ? 56u : 32u;
    char path[1024];
    uint8_t *image = NULL;
    size_t size = 0;
    uint64_t table, count, i, end = 0, base, entry;
    linux_map *map;
    int ok = 0;
    if (process->tux) {
        if (!process->emulator->elf_as_is || xxemul_elf_linux_linker(process->self_data, process->self_size)) return 1;
        if (!xxemul_elf_linux_dynamic(process->self_data, process->self_size, asked, sizeof(asked))) return 0;
        names[0] = asked;
    } else if (!process->freebsd || !(process->netbsd ? xxemul_elf_netbsd(process->self_data, process->self_size) == 1 : process->openbsd ? xxemul_elf_openbsd(process->self_data, process->self_size) == 1 : xxemul_elf_freebsd_dynamic(process->self_data, process->self_size)))
        return 1;
    if (process->netbsd) { /* a 64-bit system has the 32-bit one beside its own */
        names[0] = wide ? "/libexec/ld.elf_so" : "/libexec/ld.elf_so-i386";
        if (!wide) names[1] = "/libexec/ld.elf_so";
    } else if (process->openbsd) names[0] = "/usr/libexec/ld.so";
    for (i = 0; i < 2u && names[i] != NULL && image == NULL; ++i)
        if (process->root[0] && linux_host_path(process, names[i], path, sizeof(path))) image = linux_read_file(path, &size);
    if (image == NULL) return 0;
    if (size < 64u || memcmp(image, process->self_data, 6u) || linux_load_value(process, image + 16, 2) != 3u ||
        linux_load_value(process, image + 18, 2) != linux_load_value(process, process->self_data + 18, 2))
        goto done;
    table = linux_load_value(process, image + (wide ? 32 : 28), width);
    count = linux_load_value(process, image + (wide ? 56 : 44), 2);
    if (linux_load_value(process, image + (wide ? 54 : 42), 2) != entry_size || table > size || count > (size - table) / entry_size) goto done;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)table + (size_t)i * entry_size;
        const uint64_t offset = linux_load_value(process, p + (wide ? 8 : 4), width), address = linux_load_value(process, p + (wide ? 16 : 8), width);
        const uint64_t file_size = linux_load_value(process, p + (wide ? 32 : 16), width), memory = linux_load_value(process, p + (wide ? 40 : 20), width);
        if (linux_load_value(process, p, 4) != 1u) continue;
        if (offset > size || file_size > size - offset || file_size > memory || address > LINUX_MAX_FILE || memory > LINUX_MAX_FILE) goto done;
        if (address + memory > end) end = address + memory;
    }
    base = linux_mmap(process, 0, end, 0x22u, -1, 0);
    map = base >= (uint64_t)-(int64_t)4095 ? NULL : linux_find_map(process, base);
    if (map == NULL) goto done;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)table + (size_t)i * entry_size;
        if (linux_load_value(process, p, 4) != 1u) continue;
        memcpy(map->data + (size_t)linux_load_value(process, p + (wide ? 16 : 8), width), image + (size_t)linux_load_value(process, p + (wide ? 8 : 4), width),
               (size_t)linux_load_value(process, p + (wide ? 32 : 16), width));
    }
    process->interpreter = base;
    entry = base + linux_load_value(process, image + 24, width);
    if (process->emulator->arch == XXEMUL_ARCH_X86) process->emulator->x86.ip = entry;
    else {
        process->emulator->arm.pc = wide ? entry : entry & ~UINT64_C(1);
        if (!wide) {
            process->emulator->mode = (entry & 1u) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            process->emulator->arm.pstate = (process->emulator->arm.pstate & ~UINT32_C(0x20)) | ((entry & 1u) ? 0x20u : 0u);
        }
    }
    ok = 1;
done:
    free(image);
    return ok;
}

xxemul_linux_process *xxemul_linux_create(xxemul *emulator, const char *executable_path, const char *working_directory, int argc, const char *const *argv)
{
    xxemul_linux_process *process = linux_new_process(emulator, executable_path, working_directory);
    if (process == NULL) return NULL;
    process->self_data = linux_read_file(executable_path, &process->self_size);
    if (process->self_data == NULL || !elf_process_abi(process) || !bsd_family_new(process) || !freebsd_map_interpreter(process) || !linux_initial_stack(process, argc, argv, 0, NULL)) goto failed;
    return process;
failed:
    xxemul_linux_destroy(process);
    return NULL;
}

xxemul_linux_process *xxemul_linux_create_image(xxemul *emulator, const uint8_t *image, size_t image_size, const char *guest_executable_path,
                                                const char *working_directory, int argc, const char *const *argv, int envc, const char *const *envp)
{
    xxemul_linux_process *process;
    if (image == NULL || image_size == 0u || image_size > LINUX_MAX_FILE) return NULL;
    process = linux_new_process(emulator, guest_executable_path, working_directory);
    if (process == NULL) return NULL;
    process->self_data = (uint8_t *)malloc(image_size);
    if (process->self_data == NULL) goto failed;
    memcpy(process->self_data, image, image_size);
    process->self_size = image_size;
    process->exec_successor = 1;
    if (!elf_process_abi(process) || !bsd_family_new(process) || !freebsd_map_interpreter(process) || !linux_initial_stack(process, argc, argv, envc, envp)) goto failed;
    return process;
failed:
    xxemul_linux_destroy(process);
    return NULL;
}

static void bsd_family_leave(xxemul_linux_process *process);

void xxemul_linux_destroy(xxemul_linux_process *process)
{
    int index;
    if (process == NULL) return;
    bsd_family_leave(process);
    if (process->syscall_stats_enabled) {
        size_t number;
        fprintf(stderr, "%s %s syscall total=%" PRIu64, process->netbsd ? "netbsd" : process->openbsd ? "openbsd" : BSD_GUEST(process) ? "freebsd" : "linux",
                process->emulator->arch == XXEMUL_ARCH_X86 ? (process->is_64 ? "amd64" : "i386")
                : process->emulator->arch == XXEMUL_ARCH_PPC
                    ? (process->is_64 ? (process->big_endian ? "ppc64" : "ppc64le") : (process->big_endian ? "ppc" : "ppcle"))
                : process->emulator->arch == XXEMUL_ARCH_RISCV
                    ? (process->is_64 ? "riscv64" : "riscv32")
                : process->emulator->arch == XXEMUL_ARCH_SPARC
                    ? (process->is_64 ? "sparc64" : "sparc")
                : process->emulator->arch == XXEMUL_ARCH_ARM
                    ? (process->is_64 ? "arm64" : "arm-eabi")
                    : (process->is_64 ? (process->big_endian ? "mips-n64-be" : "mips-n64-le") : (process->big_endian ? "mips-o32-be" : "mips-o32-le")),
                process->syscall_total);
        for (number = 0; number < sizeof(process->syscall_counts) / sizeof(process->syscall_counts[0]); ++number) {
            if (process->syscall_counts[number] != 0u) fprintf(stderr, " %zu=%" PRIu64, number, process->syscall_counts[number]);
        }
        fputs(" first=", stderr);
        for (number = 0; number < process->first_syscall_count; ++number) fprintf(stderr, "%s%u", number == 0u ? "" : ",", process->first_syscalls[number]);
        fputc('\n', stderr);
    }
    for (index = 3; process->files != NULL && index < LINUX_MAX_FILES; ++index) { /* NULL: others still use them */
        linux_file_save(&process->files[index]);
        free(process->files[index].data);
    }
    free(process->files);
    for (index = 0; index < LINUX_MAX_MAPS; ++index) free(process->maps[index].data);
    for (index = 0; index < (int)process->exec_argc; ++index) free(process->exec_argv[index]);
    for (index = 0; index < (int)process->exec_envc; ++index) free(process->exec_envp[index]);
    free(process->fast_memory);
    free(process->exec_owned_image);
    free(process->self_data);
    if (process->image) xxemul_fat_close(process->image);
    xxemul_host_mounts_free(&process->mounts);
    free(process);
}

/* Mount a FAT12/16/32 disk image at a guest path prefix (Unix has no drive
 * letters). Files under `prefix` are served from the image with file access. */
xxemul_status xxemul_linux_mount_image(xxemul *emulator, const char *prefix, const char *image_path, int writable)
{
    xxemul_linux_process *process;
    xx_io_device *device;
    struct xxemul_fat *image;
    size_t n;
    if (!emulator || !emulator->linux_process || !prefix || !*prefix || !image_path || !*image_path)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    process = emulator->linux_process;
    if (process->image || strlen(prefix) >= sizeof(process->image_prefix)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    device = xxemul_host_file_open(image_path, writable ? "r+b" : "rb");
    if (!device) return XXEMUL_STATUS_INVALID_ARGUMENT;
    image = xxemul_fat_open(device, writable);
    if (!image) { xx_io_close(device); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    process->image = image;
    process->image_writable = writable;
    process->image_path[0] = '\0';
    if (strlen(image_path) < sizeof(process->image_path)) {
        memcpy(process->image_path, image_path, strlen(image_path) + 1u);
        if (!xxemul_host_path_upgrade(process->image_path, sizeof(process->image_path))) process->image_path[0] = '\0';
    }
    snprintf(process->image_prefix, sizeof(process->image_prefix), "%s", prefix);
    n = strlen(process->image_prefix);
    while (n > 1u && process->image_prefix[n - 1u] == '/') process->image_prefix[--n] = '\0';
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_linux_mount_directory(xxemul *emulator, const char *prefix, const char *host_directory)
{
    if (!emulator || !emulator->linux_process || !prefix || prefix[0] != '/' || !prefix[1]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->linux_process->image && strcmp(emulator->linux_process->image_prefix, prefix) == 0) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return xxemul_host_mounts_add(&emulator->linux_process->mounts, prefix, host_directory) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_linux_set_root(xxemul *emulator, const char *host_directory)
{
    char *copy;
    size_t length;
    if (emulator == NULL || host_directory == NULL || !*host_directory || emulator->linux_process) return XXEMUL_STATUS_INVALID_ARGUMENT;
    length = strlen(host_directory) + 1u;
    if (length > sizeof(((xxemul_linux_process *)0)->root)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    copy = (char *)malloc(length);
    if (copy == NULL) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(copy, host_directory, length);
    free(emulator->linux_root);
    emulator->linux_root = copy;
    return XXEMUL_STATUS_OK;
}

int xxemul_linux_copy_mounts(xxemul_linux_process *process, const xxemul_linux_process *previous)
{
    return xxemul_host_mounts_copy(&process->mounts, &previous->mounts);
}

void xxemul_linux_set_output(xxemul_linux_process *process, xxemul_linux_output_callback callback, void *context)
{
    if (process == NULL) return;
    process->output = callback;
    process->output_context = context;
}

int xxemul_linux_has_exited(const xxemul_linux_process *process)
{
    return process != NULL && process->exited;
}

int xxemul_linux_exit_code(const xxemul_linux_process *process)
{
    return process == NULL ? -1 : process->exit_code;
}

const uint8_t *xxemul_linux_exec_image(const xxemul_linux_process *process, size_t *size)
{
    const linux_file *file;
    if (size != NULL) *size = 0;
    if (process != NULL && process->exec_owned_image != NULL) {
        if (size != NULL) *size = process->exec_owned_size;
        return process->exec_owned_image;
    }
    if (process == NULL || process->exec_fd < 3 || process->exec_fd >= LINUX_MAX_FILES) return NULL;
    file = &process->files[process->exec_fd];
    if (!file->used) return NULL;
    if (size != NULL) *size = file->size;
    return file->data;
}

const char *xxemul_linux_working_directory(const xxemul_linux_process *process)
{
    return process == NULL ? NULL : process->workdir;
}

const char *xxemul_linux_exec_path(const xxemul_linux_process *process)
{
    return xxemul_linux_exec_image(process, NULL) == NULL ? NULL : process->exec_path;
}

int xxemul_linux_exec_is_at(const xxemul_linux_process *process)
{
    return process != NULL && process->exec_is_at;
}

int xxemul_linux_exec_dirfd(const xxemul_linux_process *process)
{
    return process == NULL ? -1 : process->exec_dirfd;
}

uint64_t xxemul_linux_exec_flags(const xxemul_linux_process *process)
{
    return process == NULL ? 0u : process->exec_flags;
}

size_t xxemul_linux_exec_argc(const xxemul_linux_process *process)
{
    return process == NULL ? 0u : process->exec_argc;
}

const char *xxemul_linux_exec_argument(const xxemul_linux_process *process, size_t index)
{
    return process == NULL || index >= process->exec_argc ? NULL : process->exec_argv[index];
}

size_t xxemul_linux_exec_envc(const xxemul_linux_process *process)
{
    return process == NULL ? 0u : process->exec_envc;
}

const char *xxemul_linux_exec_environment(const xxemul_linux_process *process, size_t index)
{
    return process == NULL || index >= process->exec_envc ? NULL : process->exec_envp[index];
}

uint64_t xxemul_linux_segment_base(const xxemul_linux_process *process, unsigned segment_index, uint16_t selector)
{
    unsigned entry = selector >> 3;
    if (process == NULL) return 0;
    if (BSD_GUEST(process) && !process->is_64 && (selector & 4u)) return entry < BSD_LDT_ENTRIES ? process->ldt_base[entry] : 0;
    if (process->is_64 || BSD_GUEST(process)) {
        if (segment_index == XXEMUL_X86_FS) return process->fs_base;
        if (segment_index == XXEMUL_X86_GS) return process->gs_base;
    }
    if ((segment_index == XXEMUL_X86_FS || segment_index == XXEMUL_X86_GS) && entry >= 6u && entry <= 8u) return process->tls_base[entry - 6u];
    return 0;
}

static uint64_t linux_arg(xxemul_linux_process *process, unsigned index)
{
    static const unsigned amd64[] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RDX, XXEMUL_X86_R10, XXEMUL_X86_R8, XXEMUL_X86_R9};
    static const unsigned i386[] = {XXEMUL_X86_RBX, XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_RSI, XXEMUL_X86_RDI, XXEMUL_X86_RBP};
    xxemul *emulator = process->emulator;
    uint64_t value;
    if (BSD_GUEST(process) && !process->is_64) return index < 8u ? process->freebsd_arguments[index] : 0;
    if (emulator->arch == XXEMUL_ARCH_MIPS && process->is_64) return index < 8u ? emulator->mips64.gpr[4u + index] : 0;
    if (index >= 6u) return 0;
    if (emulator->arch == XXEMUL_ARCH_RISCV) return emulator->riscv.x[10u + index] & (process->is_64 ? UINT64_MAX : UINT32_MAX);
    if (emulator->arch == XXEMUL_ARCH_SPARC) return emulator->sparc.r[8u + index] & (process->is_64 ? UINT64_MAX : UINT32_MAX);
    if (emulator->arch == XXEMUL_ARCH_PPC) return emulator->ppc.gpr[3u + index] & (process->is_64 ? UINT64_MAX : UINT32_MAX);
    if (emulator->arch == XXEMUL_ARCH_ARM) return emulator->arm.gpr[index] & (process->is_64 ? UINT64_MAX : UINT32_MAX);
    if (emulator->arch == XXEMUL_ARCH_MIPS) {
        if (index < 4u) return emulator->mips.gpr[4u + index];
        /* The o32 caller reserves four argument slots even for register args. */
        if (!linux_guest_value(process, (uint64_t)emulator->mips.gpr[29] + index * 4u, 4u, &value)) {
            process->argument_fault = 1;
            return 0;
        }
        return value;
    }
    return emulator->x86.gpr[process->is_64 ? amd64[index] : i386[index]] & (process->is_64 ? UINT64_MAX : UINT32_MAX);
}

static unsigned freebsd_errno(unsigned number);
static unsigned netbsd_errno(unsigned number);
static unsigned openbsd_errno(unsigned number);
static void openbsd_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault);
static void netbsd_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault);
static void bsd_signal_end(xxemul_linux_process *process, uint64_t sig);

static uint64_t linux_current_pc(const xxemul *e)
{
    if (e->arch == XXEMUL_ARCH_ARM) return e->arm.pc;
    if (e->arch == XXEMUL_ARCH_PPC) return e->ppc.pc;
    if (e->arch == XXEMUL_ARCH_RISCV) return e->riscv.pc;
    if (e->arch == XXEMUL_ARCH_MIPS)
        return e->mode == XXEMUL_MODE_MIPS64 || e->mode == XXEMUL_MODE_MIPS64_BE ? e->mips64.pc : e->mips.pc;
    return e->x86.ip;
}

/* Classic sc returns positive errno and signals failure in CR0.SO. */
static void linux_ppc_result(xxemul_ppc_state *ppc, int wide, uint64_t result)
{
    const int error = result >= (uint64_t)-(int64_t)4095;
    const uint64_t value = error ? UINT64_C(0) - result : result;
    ppc->gpr[3] = wide ? value : (uint32_t)value;
    ppc->cr = (ppc->cr & ~UINT32_C(0x10000000)) | (error ? UINT32_C(0x10000000) : 0);
}

/* The MIPS kernel returns a positive errno in v0 and a boolean in a3.
 * In particular, futex timeouts use the MIPS errno namespace. */
static void linux_mips_result(xxemul_mips_state *o32, xxemul_mips64_state *n64, int wide, uint64_t result)
{
    const int error = result >= (uint64_t)-(int64_t)4095;
    uint64_t value = error ? UINT64_C(0) - result : result;
    if (error && value == LINUX_ENOSYS) value = 89u;
    if (error && value == 110u) value = 145u; /* ETIMEDOUT */
    if (wide) {
        n64->gpr[2] = value;
        n64->gpr[7] = error ? 1u : 0u;
    } else {
        o32->gpr[2] = (uint32_t)value;
        o32->gpr[7] = error ? 1u : 0u;
    }
}

static void linux_result(xxemul_linux_process *process, uint64_t result)
{
    xxemul *emulator = process->emulator;
    if (BSD_GUEST(process)) {
        int error = result >= (uint64_t)-(int64_t)4095;
        uint64_t value = error ? UINT64_C(0) - result : result;
        if (!process->is_64) value = (uint32_t)value;
        if (error) value = process->netbsd ? netbsd_errno((unsigned)value) : process->openbsd ? openbsd_errno((unsigned)value) : freebsd_errno((unsigned)value);
        if (emulator->arch == XXEMUL_ARCH_ARM) {
            const uint32_t carry = UINT32_C(1) << 29;
            emulator->arm.gpr[0] = value;
            if (!error) emulator->arm.gpr[1] = process->is_64 ? 0 : result >> 32;
            emulator->arm.pstate = (emulator->arm.pstate & ~carry) | (error ? carry : 0);
        } else {
            emulator->x86.gpr[XXEMUL_X86_RAX] = value;
            emulator->x86.flags = (emulator->x86.flags & ~UINT64_C(1)) | (unsigned)error;
        }
    } else if (emulator->arch == XXEMUL_ARCH_ARM) {
        emulator->arm.gpr[0] = process->is_64 ? result : (uint32_t)result;
    } else if (emulator->arch == XXEMUL_ARCH_RISCV) {
        emulator->riscv.x[10] = process->is_64 ? result : (uint64_t)(int64_t)(int32_t)result;
    } else if (emulator->arch == XXEMUL_ARCH_SPARC) {
        /* The positive errno, and the carry flags tell a failure. */
        int error = result >= (uint64_t)-(int64_t)4095;
        uint64_t value = error ? UINT64_C(0) - result : result;
        emulator->sparc.r[8] = process->is_64 ? value : (uint32_t)value;
        emulator->sparc.ccr = (emulator->sparc.ccr & ~UINT32_C(0x11)) | (error ? UINT32_C(0x11) : 0);
    } else if (emulator->arch == XXEMUL_ARCH_PPC) {
        linux_ppc_result(&emulator->ppc, process->is_64, result);
    } else if (emulator->arch == XXEMUL_ARCH_MIPS) {
        linux_mips_result(&emulator->mips, &emulator->mips64, process->is_64, result);
    } else emulator->x86.gpr[XXEMUL_X86_RAX] = process->is_64 ? result : (uint32_t)result;
}

static int linux_host_path(xxemul_linux_process *process, const char *guest, char *host, size_t capacity)
{
    const char *name = guest;
#if !defined(_WIN32)
    const char separator = '/';
#endif
    size_t root_size = strlen(process->workdir);
    size_t name_size;
    const char *relative = NULL;
    const char *mounted;
    if (process->freebsd) return freebsd_host_path(process, guest, host, capacity);
    mounted = xxemul_host_mounts_unix(&process->mounts, guest, &relative);
    /* A missing file resolves too (mode 1): the caller decides whether to create it. */
    if (mounted) return xxemul_host_resolve(mounted, relative, host, capacity, 1) == 0u;
    if (name[0] == '.' && name[1] == '/') name += 2;
    name_size = strlen(name);
    if (name_size == 0 || name_size > 255u || strstr(name, "..") != NULL || strchr(name, '/') != NULL || strchr(name, '\\') != NULL || strchr(name, ':') != NULL ||
        root_size + name_size + 2u > capacity)
        return 0;
#if defined(_WIN32)
    return xxemul_host_resolve(root_size ? process->workdir : ".", name, host, capacity, 1) == 0u;
#else
    memcpy(host, process->workdir, root_size);
    if (root_size > 0 && host[root_size - 1u] != '\\' && host[root_size - 1u] != '/') host[root_size++] = separator;
    memcpy(host + root_size, name, name_size + 1u);
    return 1;
#endif
}

/* If `guest` is at or under the mounted image prefix, return the image-relative
 * path (after the prefix and any leading '/'); otherwise NULL. */
static const char *linux_image_relative(xxemul_linux_process *process, const char *guest)
{
    size_t n;
    if (!process->image || !process->image_prefix[0] || !guest) return NULL;
    n = strlen(process->image_prefix);
    if (strncmp(guest, process->image_prefix, n) != 0) return NULL;
    if (guest[n] == '\0') return guest + n;   /* the mount root itself */
    if (guest[n] != '/') return NULL;         /* "/mnt/abc" must not match prefix "/mnt/a" */
    while (guest[n] == '/') ++n;
    return guest + n;
}

/* Open an image-relative file into the in-memory file model (mirrors the host
 * path in linux_open). Returns the fd, or a negative linux_error value. */
static uint64_t linux_image_open(xxemul_linux_process *process, int fd, const char *relative, uint64_t flags)
{
    linux_file *file = linux_fd(process, fd);
    xxemul_fat_entry entry;
    int exists = xxemul_fat_stat(process->image, relative, &entry) == XXEMUL_FAT_OK && !(entry.attributes & XXEMUL_FAT_ATTR_DIRECTORY);
    if (!exists && (flags & 0x40u) == 0u) return linux_open_failed(process, fd, LINUX_ENOENT);
    if ((flags & 3u) != 0u && !process->image_writable) return linux_open_failed(process, fd, LINUX_EACCES);
    file->image_backed = 1;
    file->image = process->image;
    snprintf(file->host_path, sizeof(file->host_path), "%s", relative);
    if (exists && (flags & 0x200u) == 0u) { /* not O_TRUNC: load current contents */
        xxemul_fat_file *ff = NULL;
        uint32_t got = 0;
        if (xxemul_fat_file_open(process->image, relative, XXEMUL_FAT_O_READ, &ff) != XXEMUL_FAT_OK)
            return linux_open_failed(process, fd, LINUX_EACCES);
        file->size = file->capacity = (size_t)entry.size;
        file->data = (uint8_t *)malloc(file->size + 1u);
        if (file->data == NULL) { xxemul_fat_file_close(ff); return linux_open_failed(process, fd, LINUX_ENOMEM); }
        if (entry.size && (xxemul_fat_file_read(ff, file->data, (uint32_t)file->size, &got) != XXEMUL_FAT_OK || got != file->size)) {
            xxemul_fat_file_close(ff); return linux_open_failed(process, fd, LINUX_EIO);
        }
        xxemul_fat_file_close(ff);
    }
    if (!exists || (flags & 0x200u) != 0u) {
        file->dirty = 1; /* created or truncated */
        linux_file_changed(process, file);
    }
    if ((flags & 0x400u) != 0u) file->offset = file->size; /* O_APPEND */
    return (uint64_t)fd;
}

static int freebsd_comm_device(const char *guest); /* defined with the FreeBSD dispatcher */

/* Recognise a Linux serial device node "/dev/ttySn" (n = 0..). Returns the
 * 0-based COM index (0..3) or -1 when the path is not a supported serial port. */
static int linux_comm_device(const char *guest)
{
    const char *tail;
    if (guest == NULL || strncmp(guest, "/dev/ttyS", 9) != 0) return -1;
    tail = guest + 9;
    if (tail[0] < '0' || tail[0] > '9' || tail[1] != '\0') return -1;
    return tail[0] - '0' < 4 ? tail[0] - '0' : -1;
}

static void freebsd_flush(xxemul_linux_process *process, const char *host, int forget);
static void bsd_same_file(xxemul_linux_process *process, const linux_file *file, uint64_t from, uint64_t count);

#include "xxemul_linux_proc.inc"

static int linux_read_only(const xxemul_linux_process *process, const char *host);

static uint64_t linux_open(xxemul_linux_process *process, const char *guest, uint64_t flags, int memfd)
{
    linux_file *file;
    int fd = linux_new_fd(process);
    int exists;
    if (process->emulator->arch == XXEMUL_ARCH_MIPS) {
        uint64_t original = flags;
        flags &= ~UINT64_C(0x548);
        if (original & 0x100u) flags |= 0x40u;  /* O_CREAT */
        if (original & 0x008u) flags |= 0x400u; /* O_APPEND */
    }
    if (process->syscall_stats_enabled && !memfd) fprintf(stderr, "linux open path=\"%s\" flags=0x%" PRIx64 "\n", guest, flags);
    if (fd < 0) return linux_error(LINUX_EMFILE);
    file = linux_fd(process, fd);
    file->writable = memfd || (flags & 3u) != 0u;
    if (memfd) return (uint64_t)fd;
    if (flags & UINT64_C(0x400000)) { /* __O_TMPFILE */
        /* ARM EABI uses a different O_DIRECTORY bit from asm-generic.
         * /dev/shm is a guest-only temporary directory: unnamed files use
         * the same bounded in-memory descriptor storage as memfd_create. */
        uint64_t directory = process->emulator->arch == XXEMUL_ARCH_ARM && !process->is_64 ? UINT64_C(0x4000) : UINT64_C(0x10000);
        uint64_t access = flags & 3u;
        if (!(flags & directory) || access == 0u || access == 3u) {
            return linux_open_failed(process, fd, LINUX_EINVAL);
        }
        if (strcmp(guest, "/dev/shm") != 0) {
            return linux_open_failed(process, fd, LINUX_EPERM);
        }
        return (uint64_t)fd;
    }
    if (strcmp(guest, "/proc/self/exe") == 0 || strcmp(guest, process->self_path) == 0) {
        file->data = (uint8_t *)malloc(process->self_size + 1u);
        if (file->data == NULL) goto no_memory;
        memcpy(file->data, process->self_data, process->self_size);
        file->size = file->capacity = process->self_size;
        file->self = 1;
        file->writable = 0;
        return (uint64_t)fd;
    }
    if (!BSD_GUEST(process) && linux_proc_path(guest)) {
        if (flags & (process->emulator->arch == XXEMUL_ARCH_ARM && !process->is_64 ? 0x4000u : 0x10000u))
            return linux_open_failed(process, fd, 20); /* ENOTDIR */
        if ((flags & 3u) || (flags & 0x200u)) return linux_open_failed(process, fd, LINUX_EACCES);
        if (!linux_proc_read(process, file, guest)) goto no_memory;
        linux_copy_string(file->guest_path, sizeof(file->guest_path), guest);
        return (uint64_t)fd;
    }
    if (!BSD_GUEST(process) && strcmp(guest, "/proc/self/auxv") == 0) {
        if ((flags & 3u) != 0u) {
            return linux_open_failed(process, fd, LINUX_EACCES);
        }
        file->data = (uint8_t *)malloc(process->auxv_size + 1u);
        if (file->data == NULL) goto no_memory;
        memcpy(file->data, process->auxv_data, process->auxv_size);
        file->size = file->capacity = process->auxv_size;
        file->writable = 0;
        return (uint64_t)fd;
    }
    {
        /* A serial device node is backed by the shared UART, not a file. */
        int com = linux_comm_device(guest);
        if (com < 0 && BSD_GUEST(process)) com = freebsd_comm_device(guest);
        if (com >= 0) {
            unsigned serial_count = 0, parallel_count = 0;
            if ((flags & 3u) == 0u) { /* O_RDONLY is fine; a port is read/write. */ }
            xxemul_get_ports(process->emulator, &serial_count, &parallel_count);
            if ((unsigned)com >= serial_count)
                xxemul_set_ports(process->emulator, (unsigned)com + 1u, parallel_count);
            file->comm_port = com;
            file->writable = 1;
            return (uint64_t)fd;
        }
    }
    {
        const char *relative = linux_image_relative(process, guest);
        if (relative) return linux_image_open(process, fd, relative, flags);
    }
    if (!linux_host_path(process, guest, file->host_path, sizeof(file->host_path))) {
        const char *relative;
        return linux_open_failed(process, fd, xxemul_host_mounts_unix(&process->mounts, guest, &relative) ? LINUX_ENOENT : LINUX_EPERM);
    }
    if (process->family) freebsd_flush(process, file->host_path, 0); /* what was written so far */
#if defined(_WIN32)
    exists = xxemul_host_path_kind(file->host_path) == 1;
#else
    exists = xx_io_file_exists_a(file->host_path);
#endif
    if (!exists && (flags & 0x40u) == 0u) {
        return linux_open_failed(process, fd, LINUX_ENOENT);
    }
    if (exists && (flags & 0x203u) != 0u && linux_read_only(process, file->host_path)) {
        return linux_open_failed(process, fd, LINUX_EACCES);
    }
    if (exists && (flags & 0x200u) == 0u) {
        file->data = linux_read_file(file->host_path, &file->size);
        if (file->data == NULL) goto no_memory;
        file->capacity = file->size;
    }
    if (!exists || (flags & 0x200u) != 0u) {
        file->dirty = 1;
        linux_file_changed(process, file);
        bsd_same_file(process, file, 0, 0);
    }
    if ((flags & 0x400u) != 0u) file->offset = file->size;
    return (uint64_t)fd;
no_memory:
    return linux_open_failed(process, fd, LINUX_ENOMEM);
}

static void linux_sync_file_maps(xxemul_linux_process *process, int fd, uint64_t offset, size_t size)
{
    linux_file *file = linux_fd(process, fd);
    const xxemul_linux_process *family = process;
    unsigned member = 0;
    int index;
    int description;
    if (file == NULL) return;
    description = process->fd_table[fd];
    do for (index = 0; index < LINUX_MAX_MAPS; ++index) {
        linux_map *map = &process->maps[index];
        uint64_t begin, end;
        if (!map->used || !map->shared || map->fd != description) continue;
        begin = offset > map->file_offset ? offset : map->file_offset;
        end = offset + size;
        if (end > map->file_offset + map->size) end = map->file_offset + map->size;
        if (end > begin) memcpy(map->data + begin - map->file_offset, file->data + begin, (size_t)(end - begin));
    } while ((process = bsd_member(family, member++)) != NULL);
}

/* NetBSD, OpenBSD: a file that is open more than once has the same content
 * everywhere, also in other processes. The bytes from `from` on were changed. */
static void bsd_same_file(xxemul_linux_process *process, const linux_file *file, uint64_t from, uint64_t count)
{
    int i;
    if (process->family == NULL || !file->host_path[0]) return;
    for (i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *other = &process->files[i];
        if (other == file || !other->used || !other->open || other->image != file->image || strcmp(other->host_path, file->host_path)) continue;
        if (!linux_file_reserve(other, file->size)) continue;
        if (from > other->size) from = other->size; /* what it did not have */
        other->size = file->size;
        if (from < file->size && file->data != NULL) {
            const uint64_t left = file->size - from;
            memcpy(other->data + (size_t)from, file->data + (size_t)from, (size_t)(count > left ? left : count > 0u ? count : left));
        }
    }
}

static uint64_t linux_file_write(xxemul_linux_process *process, int fd, uint64_t guest_address, uint64_t count, uint64_t offset, int advance)
{
    linux_file *file = linux_fd(process, fd);
    uint8_t *buffer;
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (file->discard) return count;
    if (file->pipe > 1 || file->kind >= BSD_LOCAL_STREAM) return linux_error(29); /* ESPIPE */
    if (file->pipe || (advance && (file->status & 8u))) offset = file->size;
    if (!file->writable) return linux_error(LINUX_EACCES);
    if (count > LINUX_MAX_FILE || offset > LINUX_MAX_FILE || count > LINUX_MAX_FILE - offset) return linux_error(LINUX_EFBIG);
    if (count == 0) return 0;
    buffer = (uint8_t *)malloc((size_t)count);
    if (buffer == NULL) return linux_error(LINUX_ENOMEM);
    if (!linux_guest_read(process, guest_address, buffer, (size_t)count)) {
        free(buffer);
        return linux_error(LINUX_EFAULT);
    }
    if (!linux_file_reserve(file, (size_t)(offset + count))) {
        free(buffer);
        return linux_error(LINUX_ENOMEM);
    }
    memcpy(file->data + offset, buffer, (size_t)count);
    linux_sync_file_maps(process, fd, offset, (size_t)count);
    free(buffer);
    file->dirty = file->host_path[0] != '\0';
    linux_file_changed(process, file);
    bsd_same_file(process, file, offset, count);
    if (advance && !file->pipe) file->offset = offset + count;
    return count;
}

static uint64_t bsd_pipe_put(xxemul_linux_process *process, linux_file *file, uint64_t address, uint64_t count);

static uint64_t linux_write(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count)
{
    int stream = linux_stdio(process, fd);
    if (stream == 0 && process->family && xxemul_console_interactive(process->emulator)) stream = 1; /* the terminal, open for both */
    if (stream == 1 || stream == 2) {
        uint8_t *bytes;
        if (count > 1024u * 1024u) return linux_error(LINUX_EINVAL);
        if (count == 0) return 0;
        bytes = (uint8_t *)malloc((size_t)count);
        if (bytes == NULL) return linux_error(LINUX_ENOMEM);
        if (!linux_guest_read(process, address, bytes, (size_t)count)) {
            free(bytes);
            return linux_error(LINUX_EFAULT);
        }
        if (process->output != NULL) process->output(process->output_context, stream, bytes, (size_t)count);
        free(bytes);
        return count;
    }
    if (stream == 0) return linux_error(LINUX_EBADF);
    {
        linux_file *file = linux_fd(process, fd);
        if (file == NULL) return linux_error(LINUX_EBADF);
        if (BSD_LOCAL_FILE(file)) return bsd_local_io(process, file, 1, address, count, 0);
        if (file->kind >= TUX_EVENTFD) return tux_device_io(process, file, 1, address, count);
        if (file->comm_port >= 0) {
            uint8_t *bytes;
            if (count == 0) return 0;
            if (count > 1024u * 1024u) return linux_error(LINUX_EINVAL);
            bytes = (uint8_t *)malloc((size_t)count);
            if (bytes == NULL) return linux_error(LINUX_ENOMEM);
            if (!linux_guest_read(process, address, bytes, (size_t)count)) { free(bytes); return linux_error(LINUX_EFAULT); }
            xxemul_serial_transmit(process->emulator, (unsigned)file->comm_port, bytes, (size_t)count);
            free(bytes);
            return count;
        }
        if (file->net_sock >= 0) {
            uint8_t *bytes; long sent;
            if (count == 0) return 0;
            if (count > 1024u * 1024u) count = 1024u * 1024u;
            bytes = (uint8_t *)malloc((size_t)count);
            if (bytes == NULL) return linux_error(LINUX_ENOMEM);
            if (!linux_guest_read(process, address, bytes, (size_t)count)) { free(bytes); return linux_error(LINUX_EFAULT); }
            sent = xxemul_net_send(process->emulator, file->net_sock, bytes, (size_t)count);
            free(bytes);
            return sent < 0 ? linux_error((int)-sent) : (uint64_t)sent;
        }
        if (file->pipe > 1) return bsd_pipe_put(process, file, address, count);
        return linux_file_write(process, fd, address, count, file->offset, 1);
    }
}

static void linux_console_echo(void *context, const uint8_t *bytes, size_t size)
{
    xxemul_linux_process *process = (xxemul_linux_process *)context;
    if (process->output != NULL) process->output(process->output_context, 1, bytes, size);
}

/* The local flags the guest last set: 1 canonical (line) input, 2 echo. */
static unsigned linux_console_flags(const xxemul_linux_process *process)
{
    uint32_t flags;
    if (!process->terminal_stored) return 3u;
    memcpy(&flags, process->console_termios + 12, 4);
    return ((flags & (BSD_GUEST(process) ? 0x100u : 2u)) ? 1u : 0u) | ((flags & 8u) ? 2u : 0u);
}

/* What is in c_cc of a Linux terminal: INTR ^C, QUIT ^\, ERASE, KILL ^U, EOF ^D, TIME, MIN, -, START ^Q, STOP ^S,
 * SUSP ^Z, EOL, REPRINT ^R, DISCARD ^O, WERASE ^W, LNEXT ^V. */
static const uint8_t tux_terminal_keys[16] = {3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22};

/* The same for a BSD terminal, whose c_cc has another order: EOF, EOL, EOL2, ERASE, WERASE, KILL, REPRINT, ERASE2 (FreeBSD),
 * INTR, QUIT, SUSP, DSUSP, START, STOP, LNEXT, DISCARD, MIN, TIME, STATUS ^T, -. 255 is none. */
static const uint8_t bsd_terminal_keys[20] = {4, 255, 255, 127, 23, 21, 18, 8, 3, 28, 26, 25, 17, 19, 22, 15, 1, 0, 20, 255};

static void bsd_terminal_defaults(const xxemul_linux_process *process, uint8_t data[44])
{
    linux_put_value(process, data, 0, BSD_GUEST(process) ? 0x2B02u : 0x500u, 4);      /* ICRNL, IXON */
    linux_put_value(process, data, 4, BSD_GUEST(process) ? 3u : 5u, 4);               /* OPOST, ONLCR */
    linux_put_value(process, data, 8, BSD_GUEST(process) ? 0x4B00u : 0xBFu, 4);       /* CS8, CREAD */
    linux_put_value(process, data, 12, BSD_GUEST(process) ? 0x5CBu : 0x8A3Bu, 4);     /* ICANON, ECHO, ISIG */
    if (process->tux) memcpy(data + 17, tux_terminal_keys, sizeof(tux_terminal_keys));
    else if (BSD_GUEST(process)) {
        memcpy(data + 16, bsd_terminal_keys, sizeof(bsd_terminal_keys));
        linux_put_value(process, data, 36, 38400u, 4);
        linux_put_value(process, data, 40, 38400u, 4);
    }
}

static uint64_t bsd_background(xxemul_linux_process *process, uint64_t sig);

/* ioctl on standard input, output or error while a person types: a terminal.
 * Only the generic Linux request codes and the FreeBSD ones are known. */
static uint64_t linux_console_ioctl(xxemul_linux_process *process, uint64_t request, uint64_t arg)
{
    const uint32_t code = (uint32_t)request;
    const size_t size = BSD_GUEST(process) ? 44u : 36u;
    if (!xxemul_console_interactive(process->emulator)) return linux_error(LINUX_ENOTTY);
    if (code == (BSD_GUEST(process) ? 0x402C7413u : 0x5401u)) { /* TIOCGETA / TCGETS */
        uint8_t data[44] = {0};
        if (process->terminal_stored) memcpy(data, process->console_termios, size);
        else bsd_terminal_defaults(process, data);
        return linux_guest_write(process, arg, data, size) ? 0 : linux_error(LINUX_EFAULT);
    }
    if (BSD_GUEST(process) ? code >= 0x802C7414u && code <= 0x802C7416u : code >= 0x5402u && code <= 0x5404u) {
        if (BSD_AT_TERMINAL(process)) {
            const uint64_t error = bsd_background(process, BSD_SIGTTOU(process)); /* TTOU */
            if (error || process->console_blocked) return error;
        }
        if (!linux_guest_read(process, arg, process->console_termios, size)) return linux_error(LINUX_EFAULT);
        process->terminal_stored = 1;
        return 0;
    }
    if (code == (BSD_GUEST(process) ? 0x40087468u : 0x5413u)) { /* TIOCGWINSZ */
        uint8_t data[8] = {0};
        linux_put_value(process, data, 0, 25, 2);
        linux_put_value(process, data, 2, 80, 2);
        return linux_guest_write(process, arg, data, sizeof(data)) ? 0 : linux_error(LINUX_EFAULT);
    }
    return linux_error(LINUX_ENOTTY);
}

/* poll() of the terminal: whether read() would get something, without lines any key. */
static int bsd_in_front(const xxemul_linux_process *process);

static int bsd_typed(xxemul_linux_process *process)
{
    xxemul *e = process->emulator;
    const unsigned capacity = sizeof(e->key_queue) / sizeof(e->key_queue[0]);
    const int lines = (linux_console_flags(process) & 1u) != 0;
    unsigned i;
    if (lines && bsd_in_front(process)) { /* the line is shown while it is typed */
        xxemul_console_edit(e, 1u, "\n", 0, (linux_console_flags(process) & 2u) ? linux_console_echo : NULL, process);
        return e->console_ready;
    }
    if (e->console_ready || (!lines && e->console_size) || e->key_count == capacity) return 1;
    for (i = 0; i < e->key_count; ++i) {
        const uint8_t key = (uint8_t)e->key_queue[(e->key_head + i) % capacity];
        if (lines ? key == '\r' || key == '\n' || key == 4u : key != 0u) return 1;
    }
    return 0;
}

static uint64_t linux_console_read(xxemul_linux_process *process, uint64_t address, uint64_t count)
{
    uint8_t bytes[1024];
    size_t got;
    const unsigned flags = linux_console_flags(process);
    const int echo = (flags & 2u) && xxemul_console_interactive(process->emulator);
    if (count > sizeof(bytes)) count = sizeof(bytes);
    if (BSD_AT_TERMINAL(process)) {
        const uint64_t error = bsd_background(process, BSD_SIGTTIN(process)); /* TTIN */
        if (error || process->console_blocked) return error;
    }
    if (xxemul_console_read(process->emulator, bytes, (size_t)count, "\n", !(flags & 1u), echo ? linux_console_echo : NULL, process, &got) != XXEMUL_STATUS_OK) {
        process->console_blocked = 1;
        return 0;
    }
    return linux_guest_write(process, address, bytes, got) ? got : linux_error(LINUX_EFAULT);
}

static uint64_t bsd_pipe_take(xxemul_linux_process *process, linux_file *file, uint64_t address, uint64_t count);
static uint64_t freebsd_random(xxemul_linux_process *process);

static uint64_t linux_read(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count)
{
    linux_file *file = linux_fd(process, fd);
    size_t available;
    if (linux_stdio(process, fd) == 0) return linux_console_read(process, address, count);
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (BSD_LOCAL_FILE(file)) return bsd_local_io(process, file, 0, address, count, 0);
    if (file->kind >= TUX_EVENTFD) return tux_device_io(process, file, 0, address, count);
    if (file->comm_port >= 0) {
        uint8_t *bytes;
        size_t got;
        if (count == 0) return 0;
        if (count > 1024u * 1024u) count = 1024u * 1024u;
        bytes = (uint8_t *)malloc((size_t)count);
        if (bytes == NULL) return linux_error(LINUX_ENOMEM);
        got = xxemul_serial_read(process->emulator, (unsigned)file->comm_port, bytes, (size_t)count);
        if (got && !linux_guest_write(process, address, bytes, got)) { free(bytes); return linux_error(LINUX_EFAULT); }
        free(bytes);
        return got; /* 0 = no data available (a non-blocking read on an idle port). */
    }
    if (file->net_sock >= 0) {
        uint8_t *bytes; long got;
        if (count == 0) return 0;
        if (count > 1024u * 1024u) count = 1024u * 1024u;
        bytes = (uint8_t *)malloc((size_t)count);
        if (bytes == NULL) return linux_error(LINUX_ENOMEM);
        got = xxemul_net_recv(process->emulator, file->net_sock, bytes, (size_t)count);
        if (got > 0 && !linux_guest_write(process, address, bytes, (size_t)got)) { free(bytes); return linux_error(LINUX_EFAULT); }
        free(bytes);
        return got < 0 ? linux_error((int)-got) : (uint64_t)got;
    }
    if (file->directory) return linux_error(21); /* EISDIR */
    if (file->pipe > 1) return bsd_pipe_take(process, file, address, count);
    if (file->discard > 1) { /* /dev/zero, /dev/urandom */
        uint8_t bytes[512];
        uint64_t done = 0;
        if (count > 1024u * 1024u) count = 1024u * 1024u;
        while (done < count) {
            const size_t part = count - done < sizeof(bytes) ? (size_t)(count - done) : sizeof(bytes);
            size_t i;
            for (i = 0; i < part; ++i) bytes[i] = file->discard == 2 ? 0 : (uint8_t)(freebsd_random(process) >> 56);
            if (!linux_guest_write(process, address + done, bytes, part)) return done ? done : linux_error(LINUX_EFAULT);
            done += part;
        }
        return done;
    }
    if (file->pipe && file->offset >= file->size) return file->refs > 1 ? linux_error(11) : 0; /* EAGAIN while the other end is open */
    if (file->offset >= file->size) return 0;
    available = file->size - (size_t)file->offset;
    if (count < available) available = (size_t)count;
    if (!linux_guest_write(process, address, file->data + file->offset, available)) return linux_error(LINUX_EFAULT);
    file->offset += available;
    if (available && process->tux && file->guest_path[0]) tux_notify(process, file->guest_path, 1u, 0); /* IN_ACCESS */
    return available;
}

/* ioctl on a serial handle: the common termios / modem / queue / error-count
 * requests, backed by the shared UART. Non-serial fds get ENOTTY as the kernel
 * would for an unknown request. Request codes are the generic (x86/arm) values. */
static uint64_t linux_ioctl(xxemul_linux_process *process, int fd, uint64_t request, uint64_t arg)
{
    linux_file *file = linux_fd(process, fd);
    if (file == NULL) {
        /* stdio (and other valid non-file fds) exist but are not serial devices. */
        if (linux_stdio(process, fd) >= 0) return linux_console_ioctl(process, request, arg);
        return linux_error(LINUX_EBADF);
    }
    if (!file->open) return linux_error(LINUX_EBADF);
    if (file->comm_port < 0) return linux_error(LINUX_ENOTTY);
    switch (request & 0xFFFFFFFFu) {
        case 0x5401u: /* TCGETS: hand back the stored termios (kernel struct, 36 bytes). */
            return linux_guest_write(process, arg, file->comm_termios, 36u) ? 0u : linux_error(LINUX_EFAULT);
        case 0x5402u: case 0x5403u: case 0x5404u: /* TCSETS / TCSETSW / TCSETSF: store it. */
            return linux_guest_read(process, arg, file->comm_termios, 36u) ? 0u : linux_error(LINUX_EFAULT);
        case 0x540Bu: { /* TCFLSH: drain the RX queue when flushing input (0) or both (2). */
            if (arg == 0u || arg == 2u) { uint8_t tmp[64]; while (xxemul_serial_read(process->emulator, (unsigned)file->comm_port, tmp, sizeof(tmp))) {} }
            return 0u;
        }
        case 0x5415u: { /* TIOCMGET: modem input lines from the UART MSR (TIOCM_* bits). */
            unsigned msr = xxemul_serial_modem_status(process->emulator, (unsigned)file->comm_port);
            uint32_t bits = 0u;
            if (msr & 0x10u) bits |= 0x020u; /* TIOCM_CTS */
            if (msr & 0x20u) bits |= 0x100u; /* TIOCM_DSR */
            if (msr & 0x40u) bits |= 0x080u; /* TIOCM_RNG */
            if (msr & 0x80u) bits |= 0x040u; /* TIOCM_CAR (DCD) */
            return linux_guest_store(process, arg, 4u, bits) ? 0u : linux_error(LINUX_EFAULT);
        }
        case 0x5416u: case 0x5417u: case 0x5418u: /* TIOCMBIS / TIOCMBIC / TIOCMSET: accepted. */
            return 0u;
        case 0x541Bu: { /* FIONREAD / TIOCINQ: bytes waiting in the receive queue. */
            uint32_t n = xxemul_serial_rx_count(process->emulator, (unsigned)file->comm_port);
            return linux_guest_store(process, arg, 4u, n) ? 0u : linux_error(LINUX_EFAULT);
        }
        case 0x545Du: { /* TIOCGICOUNT: serial_icounter_struct; map the UART line errors. */
            unsigned e = xxemul_serial_take_line_errors(process->emulator, (unsigned)file->comm_port);
            uint8_t icount[80];
            memset(icount, 0, sizeof(icount));
            /* int cts,dsr,rng,dcd,rx,tx,frame,overrun,parity,brk,buf_overrun,... (4 bytes each) */
            linux_put_value(process, icount, 24u, (e & 0x08u) ? 1u : 0u, 4u); /* frame   (LSR FE) */
            linux_put_value(process, icount, 28u, (e & 0x02u) ? 1u : 0u, 4u); /* overrun (LSR OE) */
            linux_put_value(process, icount, 32u, (e & 0x04u) ? 1u : 0u, 4u); /* parity  (LSR PE) */
            linux_put_value(process, icount, 36u, (e & 0x10u) ? 1u : 0u, 4u); /* brk     (LSR BI) */
            return linux_guest_write(process, arg, icount, sizeof(icount)) ? 0u : linux_error(LINUX_EFAULT);
        }
        default:
            return linux_error(LINUX_ENOTTY);
    }
}

/* fcntl: enough to arm a serial fd for SIGIO (F_SETFL O_ASYNC + F_SETOWN). The
 * owner is implicit (one process), so F_SETOWN/F_GETOWN are simply accepted. */
static uint64_t linux_fcntl(xxemul_linux_process *process, int fd, uint64_t cmd, uint64_t arg)
{
    linux_file *file = linux_fd(process, fd);
    unsigned async_flag = BSD_GUEST(process) ? 0x0040u : 0x2000u; /* O_ASYNC / FASYNC */
    if (file == NULL) {
        if (linux_stdio(process, fd) >= 0) {
            switch (cmd) {
                case 1u: case 2u: case 3u: case 8u: case 9u: return 0u;
                case 4u: return 0u; /* stdio cannot raise SIGIO here; accept the flag */
                default: return linux_error(LINUX_EINVAL);
            }
        }
        return linux_error(LINUX_EBADF);
    }
    if (!file->open) return linux_error(LINUX_EBADF);
    switch (cmd) {
        case 1u: return 0u;                 /* F_GETFD */
        case 2u: return 0u;                 /* F_SETFD (FD_CLOEXEC not modelled) */
        case 3u: {                          /* F_GETFL */
            uint64_t flags = 2u;            /* O_RDWR */
            if (file->async) flags |= async_flag;
            return flags;
        }
        case 4u:                            /* F_SETFL */
            file->async = (arg & async_flag) ? 1 : 0;
            if (!file->async) file->rx_idle = 1;
            return 0u;
        case 8u: return 0u;                 /* F_SETOWN (Linux) */
        case 9u: return 0u;                 /* F_GETOWN (Linux) */
        case 5u: case 6u:                   /* F_GETOWN / F_SETOWN (FreeBSD) */
            if (BSD_GUEST(process)) return 0u;
            return linux_error(LINUX_EINVAL);
        default: return linux_error(LINUX_EINVAL);
    }
}

/* rt_sigaction records a handler. The kernel_sigaction passed by amd64 Linux is
 * { handler; flags; restorer; mask } (four 64-bit words). */
static uint64_t linux_rt_sigaction(xxemul_linux_process *process, uint64_t sig, uint64_t act, uint64_t oldact)
{
    uint64_t handler, flags, restorer, mask;
    if (sig < 1u || sig >= LINUX_NSIG) return linux_error(LINUX_EINVAL);
    if (oldact) {
        if (!linux_guest_store(process, oldact + 0u,  8u, process->sigaction_table[sig].handler) ||
            !linux_guest_store(process, oldact + 8u,  8u, process->sigaction_table[sig].flags) ||
            !linux_guest_store(process, oldact + 16u, 8u, process->sigaction_table[sig].restorer) ||
            !linux_guest_store(process, oldact + 24u, 8u, process->sigaction_table[sig].mask))
            return linux_error(LINUX_EFAULT);
    }
    if (act) {
        if (!linux_guest_value(process, act + 0u,  8u, &handler) ||
            !linux_guest_value(process, act + 8u,  8u, &flags) ||
            !linux_guest_value(process, act + 16u, 8u, &restorer) ||
            !linux_guest_value(process, act + 24u, 8u, &mask))
            return linux_error(LINUX_EFAULT);
        process->sigaction_table[sig].handler = handler;
        process->sigaction_table[sig].flags = flags;
        process->sigaction_table[sig].restorer = restorer;
        process->sigaction_table[sig].mask = mask;
    }
    return 0u;
}

/* Build a Linux amd64 rt_sigframe on the guest stack and enter the handler.
 * Layout: [pretcode][ucontext]; uc_mcontext (the saved GPRs) sits 40 bytes into
 * the ucontext, in the kernel's sigcontext field order. The saved RIP is the
 * post-SYSCALL return address the core left in RCX. */
static void linux_deliver_sigio(xxemul_linux_process *process, unsigned sig)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr;
    uint64_t sp = g[XXEMUL_X86_RSP];
    uint64_t frame = (sp - 0x200u) & ~UINT64_C(15);
    uint64_t uc = frame + 8u, mctx = uc + 40u;
    unsigned k;
    for (k = 0; k < 0x200u; k += 8u) linux_guest_store(process, frame + k, 8u, 0);
    linux_guest_store(process, frame, 8u, process->sigaction_table[sig].restorer);
    linux_guest_store(process, mctx + 0u,   8u, g[XXEMUL_X86_R8]);
    linux_guest_store(process, mctx + 8u,   8u, g[XXEMUL_X86_R9]);
    linux_guest_store(process, mctx + 16u,  8u, g[XXEMUL_X86_R10]);
    linux_guest_store(process, mctx + 24u,  8u, g[XXEMUL_X86_R11]);
    linux_guest_store(process, mctx + 32u,  8u, g[XXEMUL_X86_R12]);
    linux_guest_store(process, mctx + 40u,  8u, g[XXEMUL_X86_R13]);
    linux_guest_store(process, mctx + 48u,  8u, g[XXEMUL_X86_R14]);
    linux_guest_store(process, mctx + 56u,  8u, g[XXEMUL_X86_R15]);
    linux_guest_store(process, mctx + 64u,  8u, g[XXEMUL_X86_RDI]);
    linux_guest_store(process, mctx + 72u,  8u, g[XXEMUL_X86_RSI]);
    linux_guest_store(process, mctx + 80u,  8u, g[XXEMUL_X86_RBP]);
    linux_guest_store(process, mctx + 88u,  8u, g[XXEMUL_X86_RBX]);
    linux_guest_store(process, mctx + 96u,  8u, g[XXEMUL_X86_RDX]);
    linux_guest_store(process, mctx + 104u, 8u, g[XXEMUL_X86_RAX]);
    linux_guest_store(process, mctx + 112u, 8u, g[XXEMUL_X86_RCX]);
    linux_guest_store(process, mctx + 120u, 8u, sp);                 /* saved rsp */
    linux_guest_store(process, mctx + 128u, 8u, g[XXEMUL_X86_RCX]);  /* return rip */
    linux_guest_store(process, mctx + 136u, 8u, e->x86.flags);
    g[XXEMUL_X86_RSP] = frame;
    g[XXEMUL_X86_RDI] = sig;    /* signum */
    g[XXEMUL_X86_RSI] = 0;      /* siginfo_t* (SA_SIGINFO not modelled) */
    g[XXEMUL_X86_RDX] = uc;     /* ucontext_t* */
    e->x86.ip = process->sigaction_table[sig].handler;
    e->dos_context_transfer = 1u; /* the core resumes at x86.ip after this syscall */
    process->in_signal = 1;
}

/* rt_sigreturn: restore the context saved by linux_deliver_sigio. The restorer
 * entered this syscall with RSP pointing at the ucontext (its RET popped the
 * pretcode), so uc_mcontext is at RSP+40. */
static uint64_t linux_rt_sigreturn(xxemul_linux_process *process)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr;
    uint64_t mctx = g[XXEMUL_X86_RSP] + 40u, v = 0;
#define LINUX_SIGCTX(off) (linux_guest_value(process, mctx + (off), 8u, &v) ? v : 0u)
    g[XXEMUL_X86_R8]  = LINUX_SIGCTX(0u);
    g[XXEMUL_X86_R9]  = LINUX_SIGCTX(8u);
    g[XXEMUL_X86_R10] = LINUX_SIGCTX(16u);
    g[XXEMUL_X86_R11] = LINUX_SIGCTX(24u);
    g[XXEMUL_X86_R12] = LINUX_SIGCTX(32u);
    g[XXEMUL_X86_R13] = LINUX_SIGCTX(40u);
    g[XXEMUL_X86_R14] = LINUX_SIGCTX(48u);
    g[XXEMUL_X86_R15] = LINUX_SIGCTX(56u);
    g[XXEMUL_X86_RDI] = LINUX_SIGCTX(64u);
    g[XXEMUL_X86_RSI] = LINUX_SIGCTX(72u);
    g[XXEMUL_X86_RBP] = LINUX_SIGCTX(80u);
    g[XXEMUL_X86_RBX] = LINUX_SIGCTX(88u);
    g[XXEMUL_X86_RDX] = LINUX_SIGCTX(96u);
    g[XXEMUL_X86_RAX] = LINUX_SIGCTX(104u);
    g[XXEMUL_X86_RCX] = LINUX_SIGCTX(112u);
    g[XXEMUL_X86_RSP] = LINUX_SIGCTX(120u);
    e->x86.ip         = LINUX_SIGCTX(128u);
    e->x86.flags      = LINUX_SIGCTX(136u);
#undef LINUX_SIGCTX
    e->dos_context_transfer = 1u;
    process->in_signal = 0;
    process->signal_return = 1; /* rax is already restored; dispatch must not overwrite it */
    return g[XXEMUL_X86_RAX];
}

/* FreeBSD amd64 signal delivery. The kernel builds a sigframe, sets the three
 * register arguments (signum, &siginfo, &ucontext) and enters a trampoline that
 * calls the handler then issues sigreturn(&ucontext). We carry a per-frame
 * trampoline and use FreeBSD's real mcontext_t field order. */
/* The i386 frame: arguments for the handler, a trampoline that ends in
 * sigreturn, siginfo_t and ucontext_t. */
#include "xxemul_bsd_avx.inc"

static const uint8_t freebsd_i386_registers[] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RBP, 255u, XXEMUL_X86_RBX, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_RAX}; /* from mc_edi on */
static void freebsd_deliver32(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault, uint64_t handler, uint64_t returns)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr, sp = (uint32_t)g[XXEMUL_X86_RSP];
    freebsd_thread *self = &process->threads[process->thread_current];
    int alternate = (process->sigaction_table[sig].flags & 1u) && self->alt_size && (sp <= self->alt_stack || sp - self->alt_stack > self->alt_size); /* SA_ONSTACK */
    uint64_t sf = (uint32_t)((alternate ? self->alt_stack + self->alt_size : sp) - (bsd_avx_signal(process) ? 0x600u : 0x400u)) &
                  ~(uint64_t)(bsd_avx_signal(process) ? 63u : 15u);
    uint64_t si = sf + 64u, uc = sf + 128u, mctx = uc + 16u;
    static const uint8_t tramp[] = {
        0xFF, 0x54, 0x24, 0x10,                   /* call *16(%esp)       -> handler        */
        0x8D, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00, /* lea 128(%esp),%eax   (-> ucontext)     */
        0x50, 0xB8, 0xA1, 0x01, 0x00, 0x00,       /* push %eax; mov $417,%eax (SYS_sigreturn) */
        0x50, 0xCD, 0x80                          /* push %eax; int $0x80                   */
    };
    unsigned k;
    for (k = 0; k < 0x400u; k += 4u) linux_guest_store(process, sf + k, 4u, 0);
    linux_guest_store(process, sf, 4u, sig);
    linux_guest_store(process, sf + 4u, 4u, si);
    linux_guest_store(process, sf + 8u, 4u, uc);
    linux_guest_store(process, sf + 12u, 4u, fault);
    linux_guest_store(process, sf + 16u, 4u, handler);
    linux_guest_write(process, sf + 32u, tramp, sizeof(tramp));
    linux_guest_store(process, si, 4u, sig);
    linux_guest_store(process, si + 8u, 4u, code);
    linux_guest_store(process, si + 24u, 4u, fault);
    linux_guest_store(process, uc, 8u, returns);
    linux_guest_store(process, mctx + 4u, 4u, e->x86.segment[XXEMUL_X86_GS]);
    linux_guest_store(process, mctx + 8u, 4u, e->x86.segment[XXEMUL_X86_FS]);
    linux_guest_store(process, mctx + 12u, 4u, e->x86.segment[XXEMUL_X86_ES]);
    linux_guest_store(process, mctx + 16u, 4u, e->x86.segment[XXEMUL_X86_DS]);
    for (k = 0; k < 8u; ++k)
        if (freebsd_i386_registers[k] != 255u) linux_guest_store(process, mctx + 20u + k * 4u, 4u, g[freebsd_i386_registers[k]]);
    linux_guest_store(process, mctx + 60u, 4u, resume);       /* mc_eip */
    linux_guest_store(process, mctx + 64u, 4u, e->x86.segment[XXEMUL_X86_CS]);
    linux_guest_store(process, mctx + 68u, 4u, e->x86.flags); /* mc_eflags */
    linux_guest_store(process, mctx + 72u, 4u, sp);           /* mc_esp */
    linux_guest_store(process, mctx + 76u, 4u, e->x86.segment[XXEMUL_X86_SS]);
    linux_guest_store(process, mctx + 80u, 4u, 640u);         /* mc_len */
    linux_guest_store(process, mctx + 96u + 24u, 4u, e->x86_mxcsr);
    linux_guest_store(process, mctx + 96u + 28u, 4u, 0xffffu);
    linux_guest_write(process, mctx + 96u + 160u, e->x86.xmm, 128u); /* in mc_fpstate, laid out as by FXSAVE */
    if (!freebsd_avx_save(process, mctx, sf + 0x440u)) { bsd_signal_end(process, 11u); return; }
    g[XXEMUL_X86_RSP] = sf;
    e->x86.ip = sf + 32u;
    e->dos_context_transfer = 1u;
}
static uint64_t freebsd_sigreturn32(xxemul_linux_process *process, uint64_t ucp)
{
    xxemul *e = process->emulator;
    uint64_t mctx = ucp + 16u, v = 0;
    unsigned error = freebsd_avx_restore(process, mctx);
    unsigned k;
    if (error) return linux_error(error);
#define FREEBSD_MC(off) (linux_guest_value(process, mctx + (off), 4u, &v) ? v : 0u)
    for (k = 0; k < 8u; ++k)
        if (freebsd_i386_registers[k] != 255u) e->x86.gpr[freebsd_i386_registers[k]] = FREEBSD_MC(20u + k * 4u);
    e->x86.segment[XXEMUL_X86_GS] = (uint16_t)FREEBSD_MC(4u);
    e->x86.segment[XXEMUL_X86_FS] = (uint16_t)FREEBSD_MC(8u);
    e->x86.ip = FREEBSD_MC(60u);
    e->x86.flags = FREEBSD_MC(68u);
    e->x86.gpr[XXEMUL_X86_RSP] = FREEBSD_MC(72u);
#undef FREEBSD_MC
    if (linux_guest_value(process, mctx + 96u + 24u, 4u, &v) && v <= 0xffffu) e->x86_mxcsr = (uint32_t)v;
    linux_guest_read(process, mctx + 96u + 160u, e->x86.xmm, 128u);
    if (linux_guest_value(process, ucp, 8u, &v)) process->threads[process->thread_current].sigmask = v;
    e->dos_context_transfer = 1u;
    process->threads[process->thread_current].in_signal = 0;
    process->signal_return = 1;
    return e->x86.gpr[XXEMUL_X86_RAX];
}

/* ARM, both widths: siginfo_t at SP, ucontext_t after it, and LR points at
 * code that calls sigreturn. */
static void freebsd_deliver_arm(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault, uint64_t handler, uint64_t returns)
{
    static const uint32_t tramp64[] = {UINT32_C(0x910143e0), UINT32_C(0xd2803428), UINT32_C(0xd4000001)}; /* add x0,sp,#80; mov x8,#417; svc #0 */
    static const uint32_t tramp32[] = {UINT32_C(0xe28d0040), UINT32_C(0xe30071a1), UINT32_C(0xef000000)}; /* add r0,sp,#64; movw r7,#417; svc #0 */
    xxemul *e = process->emulator;
    freebsd_thread *self = &process->threads[process->thread_current];
    const int wide = process->is_64;
    const unsigned width = wide ? 8u : 4u;
    const uint64_t sp = e->arm.sp;
    int alternate = (process->sigaction_table[sig].flags & 1u) && self->alt_size && (sp <= self->alt_stack || sp - self->alt_stack > self->alt_size); /* SA_ONSTACK */
    const uint64_t sf = ((alternate ? self->alt_stack + self->alt_size : sp) - 0x400u) & ~UINT64_C(15);
    const uint64_t uc = sf + (wide ? 80u : 64u), mctx = uc + 16u, tramp = sf + 1000u;
    unsigned k;
    for (k = 0; k < 0x400u; k += 8u) linux_guest_store(process, sf + k, 8u, 0);
    linux_guest_store(process, sf, 4u, sig);
    linux_guest_store(process, sf + 8u, 4u, code);
    linux_guest_store(process, sf + 24u, width, fault);
    linux_guest_store(process, uc, 8u, returns);
    for (k = 0; k < (wide ? 31u : 15u); ++k) linux_guest_store(process, mctx + k * width, width, k == 13u && !wide ? sp : e->arm.gpr[k]);
    if (wide) linux_guest_store(process, mctx + 248u, 8u, sp);
    linux_guest_store(process, mctx + (wide ? 256u : 60u), width, resume);
    linux_guest_store(process, mctx + (wide ? 264u : 64u), 4u, e->arm.pstate);
    linux_guest_write(process, wide ? mctx + 272u : sf + 288u, e->arm.v, sizeof(e->arm.v));
    linux_guest_store(process, wide ? mctx + 784u : sf + 800u, 4u, e->arm.fpsr);
    linux_guest_store(process, wide ? mctx + 788u : sf + 804u, 4u, e->arm.fpcr);
    if (!wide) {
        linux_guest_store(process, mctx + 68u, 4u, 264u); /* mc_vfp_size and mc_vfp_ptr */
        linux_guest_store(process, mctx + 72u, 4u, sf + 288u);
    }
    for (k = 0; k < 3u; ++k) linux_guest_store(process, tramp + k * 4u, 4u, wide ? tramp64[k] : tramp32[k]);
    e->arm.gpr[0] = sig;
    e->arm.gpr[1] = sf;
    e->arm.gpr[2] = uc;
    e->arm.gpr[wide ? 30 : 14] = tramp;
    e->arm.sp = sf;
    e->arm.pc = wide ? handler : handler & ~UINT64_C(1);
    if (!wide) {
        e->mode = (handler & 1u) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        e->arm.pstate = (e->arm.pstate & ~UINT32_C(0x0600fc20)) | ((handler & 1u) ? UINT32_C(0x20) : 0u); /* not inside an IT block */
    }
    e->arm_exclusive_size = 0u;
}
static uint64_t freebsd_sigreturn_arm(xxemul_linux_process *process, uint64_t ucp)
{
    xxemul *e = process->emulator;
    const int wide = process->is_64;
    const unsigned width = wide ? 8u : 4u;
    const uint64_t mctx = ucp + 16u;
    uint64_t v = 0;
    unsigned k;
#define FREEBSD_MC(off, size) (linux_guest_value(process, mctx + (off), size, &v) ? v : 0u)
    if (!linux_guest_value(process, ucp, 8u, &v)) return linux_error(LINUX_EFAULT);
    process->threads[process->thread_current].sigmask = v;
    for (k = 0; k < (wide ? 31u : 15u); ++k)
        if (wide || k != 13u) e->arm.gpr[k] = FREEBSD_MC(k * width, width);
    e->arm.sp = FREEBSD_MC(wide ? 248u : 52u, width);
    e->arm.pc = FREEBSD_MC(wide ? 256u : 60u, width);
    e->arm.pstate = (uint32_t)FREEBSD_MC(wide ? 264u : 64u, 4u);
    if (wide) {
        linux_guest_read(process, mctx + 272u, e->arm.v, sizeof(e->arm.v));
        e->arm.fpsr = (uint32_t)FREEBSD_MC(784u, 4u);
        e->arm.fpcr = (uint32_t)FREEBSD_MC(788u, 4u);
    } else {
        const uint64_t vfp = FREEBSD_MC(72u, 4u);
        if (vfp && linux_guest_read(process, vfp, e->arm.v, sizeof(e->arm.v))) {
            if (linux_guest_value(process, vfp + 512u, 4u, &v)) e->arm.fpsr = (uint32_t)v;
            if (linux_guest_value(process, vfp + 516u, 4u, &v)) e->arm.fpcr = (uint32_t)v;
        }
        e->mode = (e->arm.pstate & UINT32_C(0x20)) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
    }
#undef FREEBSD_MC
    e->arm_exclusive_size = 0u;
    process->threads[process->thread_current].in_signal = 0;
    process->signal_return = 1;
    return e->arm.gpr[0];
}

static void tux_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault);
static int bsd_stop(xxemul_linux_process *process, uint64_t sig);

static void freebsd_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr;
    uint64_t sp = g[XXEMUL_X86_RSP];
    freebsd_thread *self = &process->threads[process->thread_current];
    struct linux_sigaction *action = &process->sigaction_table[sig];
    uint64_t handler, returns;
    int alternate = (process->sigaction_table[sig].flags & 1u) && self->alt_size && (sp <= self->alt_stack || sp - self->alt_stack > self->alt_size); /* SA_ONSTACK */
    uint64_t sf = ((alternate ? self->alt_stack + self->alt_size : sp) - (bsd_avx_signal(process) ? 0x600u : 0x400u)) &
                  ~(uint64_t)(bsd_avx_signal(process) ? 63u : 15u);
    uint64_t si = sf + 32u, uc = sf + 160u, mctx = uc + 16u; /* uc_sigmask(16) then mcontext */
    static const uint8_t tramp[] = {
        0xFF, 0x14, 0x24,                               /* call *(%rsp)   -> handler        */
        0x48, 0x8D, 0xBC, 0x24, 0xA0, 0x00, 0x00, 0x00, /* lea 0xA0(%rsp),%rdi  (-> ucontext) */
        0xB8, 0xA1, 0x01, 0x00, 0x00,                   /* mov $417,%eax   (SYS_sigreturn)  */
        0x0F, 0x05                                      /* syscall                          */
    };
    unsigned k;
    process->console_blocked = 0; /* a read is over, or made again after the handler */
    if (process->netbsd) {
        netbsd_deliver(process, sig, resume, code, fault);
        return;
    }
    if (process->openbsd) {
        openbsd_deliver(process, sig, resume, code, fault);
        return;
    }
    if (process->tux) {
        tux_deliver(process, sig, resume, code, fault);
        return;
    }
    if (self->mask_saved) self->sigmask = self->saved_mask; /* the handler returns to the mask before sigsuspend */
    self->mask_saved = 0;
    self->retrying = 0;
    returns = self->sigmask;
    self->sigmask |= action->mask & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16);
    if (!(action->flags & 0x10u)) self->sigmask |= UINT64_C(1) << (sig - 1u); /* SA_NODEFER */
    handler = action->handler;
    if (action->flags & 4u) action->handler = 0;                              /* SA_RESETHAND */
    if (e->arch == XXEMUL_ARCH_ARM) {
        freebsd_deliver_arm(process, sig, resume, code, fault, handler, returns);
        return;
    }
    if (!process->is_64) {
        freebsd_deliver32(process, sig, resume, code, fault, handler, returns);
        return;
    }
    for (k = 0; k < 0x400u; k += 8u) linux_guest_store(process, sf + k, 8u, 0);
    linux_guest_store(process, sf + 0u, 8u, handler);          /* SIGF_HANDLER */
    linux_guest_write(process, sf + 8u, tramp, sizeof(tramp));
    linux_guest_store(process, mctx + 8u,   8u, g[XXEMUL_X86_RDI]);
    linux_guest_store(process, mctx + 16u,  8u, g[XXEMUL_X86_RSI]);
    linux_guest_store(process, mctx + 24u,  8u, g[XXEMUL_X86_RDX]);
    linux_guest_store(process, mctx + 32u,  8u, g[XXEMUL_X86_RCX]);
    linux_guest_store(process, mctx + 40u,  8u, g[XXEMUL_X86_R8]);
    linux_guest_store(process, mctx + 48u,  8u, g[XXEMUL_X86_R9]);
    linux_guest_store(process, mctx + 56u,  8u, g[XXEMUL_X86_RAX]);
    linux_guest_store(process, mctx + 64u,  8u, g[XXEMUL_X86_RBX]);
    linux_guest_store(process, mctx + 72u,  8u, g[XXEMUL_X86_RBP]);
    linux_guest_store(process, mctx + 80u,  8u, g[XXEMUL_X86_R10]);
    linux_guest_store(process, mctx + 88u,  8u, g[XXEMUL_X86_R11]);
    linux_guest_store(process, mctx + 96u,  8u, g[XXEMUL_X86_R12]);
    linux_guest_store(process, mctx + 104u, 8u, g[XXEMUL_X86_R13]);
    linux_guest_store(process, mctx + 112u, 8u, g[XXEMUL_X86_R14]);
    linux_guest_store(process, mctx + 120u, 8u, g[XXEMUL_X86_R15]);
    linux_guest_store(process, mctx + 136u, 8u, fault);        /* mc_addr */
    linux_guest_store(process, mctx + 160u, 8u, resume);       /* mc_rip */
    linux_guest_store(process, mctx + 168u, 8u, 0x43u);        /* mc_cs */
    linux_guest_store(process, mctx + 176u, 8u, e->x86.flags); /* mc_rflags */
    linux_guest_store(process, mctx + 184u, 8u, sp);           /* mc_rsp */
    linux_guest_store(process, mctx + 192u, 8u, 0x3bu);        /* mc_ss */
    linux_guest_store(process, mctx + 200u, 8u, 800u);         /* mc_len */
    linux_guest_store(process, mctx + 224u + 24u, 4u, e->x86_mxcsr);
    linux_guest_store(process, mctx + 224u + 28u, 4u, 0xffffu);
    linux_guest_write(process, mctx + 224u + 160u, e->x86.xmm, sizeof(e->x86.xmm)); /* in mc_fpstate, laid out as by FXSAVE */
    if (!freebsd_avx_save(process, mctx, sf + 0x440u)) { bsd_signal_end(process, 11u); return; }
    linux_guest_store(process, uc, 8u, returns);
    linux_guest_store(process, si, 4u, sig);
    linux_guest_store(process, si + 8u, 4u, code);
    linux_guest_store(process, si + 24u, 8u, fault);           /* si_addr */
    g[XXEMUL_X86_RSP] = sf;
    g[XXEMUL_X86_RDI] = sig;
    g[XXEMUL_X86_RSI] = si;
    g[XXEMUL_X86_RDX] = uc;
    e->x86.ip = sf + 8u; /* the trampoline calls the handler, then sigreturn(&uc) */
    e->dos_context_transfer = 1u;
}

/* The default is to end the program, but not for URG, CONT, CHLD, IO, WINCH and INFO (Linux: not IO);
 * STOP, TSTP, TTIN and TTOU stop it (bsd_signal_stops). */
static int bsd_signal_harmless(const xxemul_linux_process *process, uint64_t sig)
{
    if (TUX_MIPS(process)) return sig == 18u || sig == 25u || sig == 21u || sig == 20u;
    if (process->tux) return sig == 17u || sig == 18u || sig == 23u || sig == 28u; /* CHLD, CONT, URG, WINCH */
    return sig == 16u || sig == 19u || sig == 20u || sig == 23u || sig == 28u || sig == 29u;
}

static int bsd_signal_stops(const xxemul_linux_process *process, uint64_t sig)
{
    return sig == BSD_SIGSTOP(process) || sig == BSD_SIGTSTP(process) || sig == BSD_SIGTTIN(process) || sig == BSD_SIGTTOU(process);
}

/* The child of vfork, which has its parent's memory while that waits, stops only after exec: the signals that wait for it. */
static uint64_t bsd_held(const xxemul_linux_process *process)
{
    uint64_t held = 0;
    unsigned sig;
    if (!BSD_GUEST(process) || process->vfork_parent == NULL) return 0;
    for (sig = 17; sig <= 22u; ++sig)
        if (bsd_signal_stops(process, sig) && process->sigaction_table[sig].handler == 0u) held |= UINT64_C(1) << sig;
    return held;
}

static void bsd_signal_end(xxemul_linux_process *process, uint64_t sig)
{
    process->stopped = 0;
    process->exited = 1;
    process->exit_code = (int)(128u + sig);
    process->end_signal = (int)sig;
    process->emulator->halted = 1;
}

/* After each syscall, deliver SIGIO to a process that armed a serial fd with
 * O_ASYNC once its receive queue goes non-empty (amd64 only). */
static void linux_signal_poll(xxemul_linux_process *process)
{
    xxemul *e = process->emulator;
    unsigned sig, i;
    uint64_t handler, resume;
    if (process->freebsd ? process->threads[process->thread_current].in_signal : process->in_signal) return;
    if (!process->freebsd && (e->arch != XXEMUL_ARCH_X86 || !process->is_64)) return; /* no frame for the others */
    resume = e->arch != XXEMUL_ARCH_X86 || e->dos_context_transfer ? linux_current_pc(e) : process->is_64 ? e->x86.gpr[XXEMUL_X86_RCX] : (uint32_t)(e->x86.ip + 2u);
    if (process->freebsd && (process->bsd_pending | process->threads[process->thread_current].pending)) {
        freebsd_thread *self = &process->threads[process->thread_current];
        const uint64_t due = (process->bsd_pending | self->pending) & ~self->sigwait & ~bsd_held(process);
        for (sig = 1; sig < LINUX_NSIG; ++sig) {
            const uint64_t bit = UINT64_C(1) << sig;
            if (!(due & bit) || (self->sigmask >> (sig - 1u) & 1u)) continue;
            if (self->pending & bit) self->pending &= ~bit;
            else process->bsd_pending &= ~bit;
            if (process->sigaction_table[sig].handler == 0u && bsd_signal_stops(process, sig)) {
                if (bsd_stop(process, sig)) return;
                continue;
            }
            if (process->sigaction_table[sig].handler == 0u && !bsd_signal_harmless(process, sig)) {
                bsd_signal_end(process, sig); /* it was blocked until now */
                return;
            }
            if (process->sigaction_table[sig].handler <= 1u) continue;
            freebsd_deliver(process, sig, resume, 0x10007u /* SI_LWP */, 0);
            return;
        }
    }
    sig = BSD_GUEST(process) ? 23u : TUX_MIPS(process) ? 22u : 29u; /* SIGIO */
    handler = process->sigaction_table[sig].handler;
    for (i = 3; i < (unsigned)LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        unsigned rx;
        if (!file->used || !file->open || file->comm_port < 0) continue;
        rx = xxemul_serial_rx_count(e, (unsigned)file->comm_port);
        if (rx == 0u) { file->rx_idle = 1; continue; }
        if (file->async && file->rx_idle && handler > 1u && !(process->freebsd && (process->threads[process->thread_current].sigmask >> (sig - 1u) & 1u))) {
            file->rx_idle = 0;
            if (process->freebsd) freebsd_deliver(process, sig, resume, 0, 0);
            else linux_deliver_sigio(process, sig);
            return;
        }
    }
}

static uint64_t linux_pread(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count, uint64_t offset)
{
    linux_file *file = linux_fd(process, fd);
    size_t available;
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (file->pipe > 1 || file->kind >= BSD_LOCAL_STREAM) return linux_error(29); /* ESPIPE */
    if (offset > INT64_MAX) return linux_error(LINUX_EINVAL);
    if (offset >= file->size) return 0;
    available = file->size - (size_t)offset;
    if (count < available) available = (size_t)count;
    return linux_guest_write(process, address, file->data + offset, available) ? available : linux_error(LINUX_EFAULT);
}

static uint64_t linux_readv(xxemul_linux_process *process, int fd, uint64_t vector, uint64_t count)
{
    uint64_t result = 0, index;
    unsigned width = process->is_64 ? 8u : 4u;
    if (count > 1024u) return linux_error(LINUX_EINVAL);
    for (index = 0; index < count; ++index) {
        uint64_t address, size, got;
        uint64_t entry = vector + index * width * 2u;
        if (!linux_guest_value(process, entry, width, &address) || !linux_guest_value(process, entry + width, width, &size))
            return result ? result : linux_error(LINUX_EFAULT);
        if (size > 1024u * 1024u || result > 1024u * 1024u - size) return result ? result : linux_error(LINUX_EINVAL);
        got = linux_read(process, fd, address, size);
        if (process->console_blocked) {
            if (result) process->console_blocked = 0; /* a short read of what was there */
            return result;
        }
        if ((int64_t)got < 0) return result ? result : got;
        result += got;
        if (got != size) break;
    }
    return result;
}

static uint64_t linux_writev(xxemul_linux_process *process, int fd, uint64_t vector, uint64_t count)
{
    uint64_t result = 0;
    uint64_t index;
    unsigned width = process->is_64 ? 8u : 4u;
    if (count > 1024u) return linux_error(LINUX_EINVAL);
    for (index = 0; index < count; ++index) {
        uint64_t address, size, written;
        uint64_t entry = vector + index * width * 2u;
        if (!linux_guest_value(process, entry, width, &address) || !linux_guest_value(process, entry + width, width, &size)) return linux_error(LINUX_EFAULT);
        if (size > 1024u * 1024u || result > 1024u * 1024u - size) return linux_error(LINUX_EINVAL);
        written = linux_write(process, fd, address, size);
        if ((int64_t)written < 0) return written;
        result += written;
        if (written != size) break;
    }
    return result;
}

static uint64_t linux_lseek(xxemul_linux_process *process, int fd, int64_t displacement, uint64_t whence)
{
    linux_file *file = linux_fd(process, fd);
    uint64_t base;
    uint64_t position;
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (file->pipe > 1 || file->kind >= BSD_LOCAL_STREAM) return linux_error(29); /* ESPIPE */
    if (whence > 2u) return linux_error(LINUX_EINVAL);
    base = whence == 1u ? file->offset : (whence == 2u ? file->size : 0u);
    if (displacement < 0) {
        uint64_t negative = (uint64_t)(-(displacement + 1)) + 1u;
        if (negative > base) return linux_error(LINUX_EINVAL);
        position = base - negative;
    } else {
        if ((uint64_t)displacement > LINUX_MAX_FILE - base) return linux_error(LINUX_EINVAL);
        position = base + (uint64_t)displacement;
    }
    file->offset = position;
    return position;
}

/* Linux stat layouts differ even between 32-bit ABIs. Store each field in
 * guest byte order rather than copying a host structure. */
static int linux_stat_buffer(xxemul_linux_process *process, uint64_t address, uint64_t size)
{
    uint8_t data[144];
    size_t length;
    uint32_t mode = process->stat_terminal ? 0020620u : process->stat_read_only ? 0100444u : 0100644u;
    memset(data, 0, sizeof(data));
    if (process->emulator->arch == XXEMUL_ARCH_MIPS) {
        length = process->legacy_stat ? 144u : 104u;
        linux_put_value(process, data, 0, 1, 4);
        linux_put_value(process, data, 16, 1, process->legacy_stat ? 4 : 8);
        linux_put_value(process, data, process->legacy_stat ? 20 : 24, mode, 4);
        linux_put_value(process, data, process->legacy_stat ? 24 : 28, 1, 4);
        linux_put_value(process, data, process->legacy_stat ? 48 : 56, size, process->legacy_stat ? 4 : 8);
        linux_put_value(process, data, process->legacy_stat ? 80 : 88, 4096, 4);
        linux_put_value(process, data, process->legacy_stat ? 84 : 96, (size + 511u) / 512u, process->legacy_stat ? 4 : 8);
    } else if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        if (process->is_64) {
            length = 128u;
            linux_put_value(process, data, 0, 1, 8);
            linux_put_value(process, data, 8, 1, 8);
            linux_put_value(process, data, 16, mode, 4);
            linux_put_value(process, data, 20, 1, 4);
            linux_put_value(process, data, 48, size, 8);
            linux_put_value(process, data, 56, 4096, 4);
            linux_put_value(process, data, 64, (size + 511u) / 512u, 8);
        } else if (process->legacy_stat) {
            length = 64u;
            linux_put_value(process, data, 0, 1, 4);
            linux_put_value(process, data, 4, 1, 4);
            linux_put_value(process, data, 8, mode, 2);
            linux_put_value(process, data, 10, 1, 2);
            linux_put_value(process, data, 20, size, 4);
            linux_put_value(process, data, 24, 4096, 4);
            linux_put_value(process, data, 28, (size + 511u) / 512u, 4);
        } else {
            length = 104u;
            linux_put_value(process, data, 0, 1, 8);
            linux_put_value(process, data, 12, 1, 4);
            linux_put_value(process, data, 16, mode, 4);
            linux_put_value(process, data, 20, 1, 4);
            linux_put_value(process, data, 48, size, 8);
            linux_put_value(process, data, 56, 4096, 4);
            linux_put_value(process, data, 64, (size + 511u) / 512u, 8);
            linux_put_value(process, data, 96, 1, 8);
        }
    } else if (process->is_64) {
        length = 144u;
        linux_put_value(process, data, 0, 1, 8);
        linux_put_value(process, data, 8, 1, 8);
        linux_put_value(process, data, 16, 1, 8);
        linux_put_value(process, data, 24, mode, 4);
        linux_put_value(process, data, 48, size, 8);
        linux_put_value(process, data, 56, 4096, 8);
        linux_put_value(process, data, 64, (size + 511u) / 512u, 8);
    } else {
        length = 96u;
        linux_put_value(process, data, 0, 1, 8);
        linux_put_value(process, data, 12, 1, 4);
        linux_put_value(process, data, 16, mode, 4);
        linux_put_value(process, data, 20, 1, 4);
        linux_put_value(process, data, 44, size, 8);
        linux_put_value(process, data, 52, 4096, 4);
        linux_put_value(process, data, 56, (size + 511u) / 512u, 8);
        linux_put_value(process, data, 88, 1, 8);
    }
    return linux_guest_write(process, address, data, length);
}

static int linux_host_size(xxemul_linux_process *process, const char *guest, uint64_t *size)
{
    char path[1024];
    xx_io_device *io;
    int64_t length;
    if (!BSD_GUEST(process) && linux_proc_path(guest)) {
        *size = 0;
        return 1;
    }
    if (strcmp(guest, "/proc/self/exe") == 0 || strcmp(guest, process->self_path) == 0) {
        *size = process->self_size;
        return 1;
    }
    if (!linux_host_path(process, guest, path, sizeof(path))) return 0;
    io = xxemul_host_file_open(path, "rb");
    if (io == NULL) return 0;
    length = xx_io_total_size(io);
    xx_io_close(io);
    if (length < 0) return 0;
    *size = (uint64_t)length;
    return 1;
}

static int linux_guest_read_only(xxemul_linux_process *process, const char *guest)
{
    char path[1024];
    return linux_host_path(process, guest, path, sizeof(path)) && linux_read_only(process, path);
}

static uint64_t linux_fstat(xxemul_linux_process *process, int fd, uint64_t address)
{
    linux_file *file;
    int stored;
    if (linux_stdio(process, fd) >= 0) {
        process->stat_terminal = xxemul_console_interactive(process->emulator);
        stored = linux_stat_buffer(process, address, 0);
        process->stat_terminal = 0;
        return stored ? 0 : linux_error(LINUX_EFAULT);
    }
    file = linux_fd(process, fd);
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    process->stat_read_only = file->host_path[0] && !file->image_backed && linux_read_only(process, file->host_path);
    stored = linux_stat_buffer(process, address, file->size);
    process->stat_read_only = 0;
    return stored ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t linux_stat(xxemul_linux_process *process, uint64_t path_address, uint64_t result_address)
{
    char guest[1024];
    uint64_t size;
    int stored;
    if (!linux_guest_string(process, path_address, guest, sizeof(guest))) return linux_error(LINUX_EFAULT);
    if (!linux_host_size(process, guest, &size)) return linux_error(LINUX_ENOENT);
    process->stat_read_only = linux_guest_read_only(process, guest);
    stored = linux_stat_buffer(process, result_address, size);
    process->stat_read_only = 0;
    return stored ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t linux_statx(xxemul_linux_process *process)
{
    char guest[1024];
    uint8_t data[256];
    uint64_t size;
    uint64_t address = linux_arg(process, 4);
    int fd = (int)(int32_t)linux_arg(process, 0);
    int read_only;
    if (!linux_guest_string(process, linux_arg(process, 1), guest, sizeof(guest))) return linux_error(LINUX_EFAULT);
    if (guest[0] == '\0' && (linux_arg(process, 2) & 0x1000u) != 0u) {
        linux_file *file = linux_fd(process, fd);
        if (file == NULL) return linux_error(LINUX_EBADF);
        size = file->size;
        read_only = file->host_path[0] && !file->image_backed && linux_read_only(process, file->host_path);
    } else if (!linux_host_size(process, guest, &size)) {
        return linux_error(LINUX_ENOENT);
    } else {
        read_only = linux_guest_read_only(process, guest);
    }
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, 0x7ffu, 4);
    linux_put_value(process, data, 4, 4096u, 4);
    linux_put_value(process, data, 16, 1u, 4);
    linux_put_value(process, data, 28, read_only ? 0100444u : 0100644u, 2);
    linux_put_value(process, data, 32, 1u, 8);
    linux_put_value(process, data, 40, size, 8);
    linux_put_value(process, data, 48, (size + 511u) / 512u, 8);
    return linux_guest_write(process, address, data, sizeof(data)) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t linux_mmap(xxemul_linux_process *process, uint64_t address, uint64_t length, uint64_t flags, int fd, uint64_t offset)
{
    uint64_t size;
    linux_file *file = NULL;
    linux_map *map = NULL;
    int index;
    const uint64_t largest = process->freebsd ? FREEBSD_MAX_MAP : LINUX_MAX_MAP;
    if (length == 0 || length > UINT64_MAX - LINUX_PAGE + 1u) return linux_error(LINUX_EINVAL);
    if (length > largest) return linux_error(process->freebsd ? LINUX_ENOMEM : LINUX_EINVAL);
    size = linux_align_up(length, LINUX_PAGE);
    if (size > largest) return linux_error(LINUX_ENOMEM);
    if ((flags & 0x20u) == 0u) {
        file = linux_fd(process, fd);
        if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
        if (file->kind >= BSD_LOCAL_STREAM) return linux_error(19); /* ENODEV */
    }
    if ((flags & 0x10u) != 0u) {
        if ((address & (LINUX_PAGE - 1u)) != 0u || address == 0u) return linux_error(LINUX_EINVAL);
        if (address > UINT64_MAX - size) return linux_error(LINUX_ENOMEM);
    } else {
        uint64_t original_start = process->emulator->region_address;
        uint64_t original_end = original_start + process->emulator->region_size;
        uint64_t ceiling = process->is_64 ? UINT64_C(0x700000000000) : UINT64_C(0xf0000000);
        if (address == 0 || (address & (LINUX_PAGE - 1u)) != 0u) address = process->next_map;
        if (address > ceiling - size - (LINUX_PAGE - 1u)) address = process->next_map;
        address = linux_align_up(address, LINUX_PAGE);
        for (;;) {
            int conflict = address < original_end && original_start < address + size;
            if (!conflict) {
                for (index = 0; index < LINUX_MAX_MAPS; ++index) {
                    linux_map *candidate = &process->maps[index];
                    if (candidate->used && address < candidate->base + candidate->size && candidate->base < address + size) {
                        conflict = 1;
                        break;
                    }
                }
            }
            if (!conflict) break;
            if (address > ceiling - size) return linux_error(LINUX_ENOMEM);
            address = linux_align_up(address + size, LINUX_PAGE);
        }
        process->next_map = address + size;
    }
    if (!process->is_64 && (address > UINT32_MAX || size > UINT32_MAX - address)) return linux_error(LINUX_ENOMEM);
    for (index = 0; index < LINUX_MAX_MAPS; ++index) {
        if (!process->maps[index].used) {
            map = &process->maps[index];
            break;
        }
    }
    if (map == NULL) return linux_error(LINUX_ENOMEM);
    map->data = (uint8_t *)calloc(1u, (size_t)size);
    if (map->data == NULL) return linux_error(LINUX_ENOMEM);
    map->base = address;
    map->size = size;
    map->fd = file == NULL ? -1 : process->fd_table[fd]; /* description index */
    map->file_offset = offset;
    map->shared = file != NULL && (flags & 1u) != 0u;
    map->common = file == NULL && (flags & 1u) != 0u;
    map->generation = ++process->map_generation;
    map->used = 1;
    if (index >= process->map_limit) process->map_limit = index + 1;
    linux_forget_fast_memory(process);
    if (file != NULL && offset < file->size) {
        size_t available = file->size - (size_t)offset;
        if (available > (size_t)size) available = (size_t)size;
        memcpy(map->data, file->data + offset, available);
    }
    return address;
}

static uint64_t linux_munmap(xxemul_linux_process *process, uint64_t address, uint64_t length)
{
    int index;
    if (length == 0 || (address & (LINUX_PAGE - 1u)) != 0u) return linux_error(LINUX_EINVAL);
    if (address > UINT64_MAX - length) return linux_error(LINUX_EINVAL);
    for (index = 0; index < LINUX_MAX_MAPS; ++index) {
        linux_map *map = &process->maps[index];
        if (map->used && address <= map->base && length >= map->size && address + length >= map->base + map->size) {
            free(map->data);
            memset(map, 0, sizeof(*map));
        }
    }
    linux_forget_fast_memory(process);
    return 0;
}

static uint64_t linux_brk(xxemul_linux_process *process, uint64_t requested)
{
    if (process->brk_base == 0u) {
        /* Some 32-bit start code (Watcom) takes the first break as the lowest stack address, so it
         * must lie below the stack, which is at the end of the image region. */
        const uint64_t size = 16u * 1024u * 1024u, region = process->emulator->region_address, next = process->next_map;
        const int below = !process->is_64 && region >= 2u * size;
        uint64_t result = linux_mmap(process, below ? (region - size - LINUX_PAGE) & ~(uint64_t)(LINUX_PAGE - 1u) : 0, size, 0x22u, -1, 0);
        if ((int64_t)result < 0) return 0;
        if (result < region) process->next_map = next;
        process->brk_base = result;
        process->brk_current = result;
    }
    if (requested >= process->brk_base && requested <= process->brk_base + 16u * 1024u * 1024u) process->brk_current = requested;
    return process->brk_current;
}

static uint64_t linux_readlink(xxemul_linux_process *process, uint64_t address, uint64_t output, uint64_t capacity)
{
    char guest[1024];
    size_t length;
    if (!linux_guest_string(process, address, guest, sizeof(guest))) return linux_error(LINUX_EFAULT);
    if (strcmp(guest, "/proc/self/exe") != 0) return linux_error(LINUX_ENOENT);
    length = strlen(process->self_path);
    if (capacity < length) length = (size_t)capacity;
    return linux_guest_write(process, output, process->self_path, length) ? length : linux_error(LINUX_EFAULT);
}

static int linux_fd_path(const char *path)
{
    const char *marker = strstr(path, "/fd/");
    char *end;
    long fd;
    if (marker == NULL) return -1;
    fd = strtol(marker + 4, &end, 10);
    if (end == marker + 4 || *end != '\0' || fd < 3 || fd >= LINUX_MAX_FDS) return -1;
    return (int)fd;
}

static void linux_clear_exec_vectors(xxemul_linux_process *process)
{
    size_t index;
    for (index = 0; index < process->exec_argc; ++index) {
        free(process->exec_argv[index]);
        process->exec_argv[index] = NULL;
    }
    for (index = 0; index < process->exec_envc; ++index) {
        free(process->exec_envp[index]);
        process->exec_envp[index] = NULL;
    }
    process->exec_argc = 0;
    process->exec_envc = 0;
}

static unsigned linux_capture_exec_vector(xxemul_linux_process *process, uint64_t address, char **strings, size_t *count)
{
    unsigned width = process->is_64 ? 8u : 4u;
    size_t index;
    *count = 0;
    if (address == 0u) return 0;
    for (index = 0; index <= LINUX_MAX_EXEC_STRINGS; ++index) {
        uint64_t string_address;
        char buffer[32768];
        size_t length;
        if (!linux_guest_value(process, address + index * width, width, &string_address)) return LINUX_EFAULT;
        if (string_address == 0u) return 0;
        if (index == LINUX_MAX_EXEC_STRINGS) return 7u; /* E2BIG */
        if (!linux_guest_string(process, string_address, buffer, sizeof(buffer))) return LINUX_EFAULT;
        length = strlen(buffer) + 1u;
        strings[index] = (char *)malloc(length);
        if (strings[index] == NULL) return LINUX_ENOMEM;
        memcpy(strings[index], buffer, length);
        *count = index + 1u;
    }
    return 7u;
}

static uint64_t bsd_follow_links(xxemul_linux_process *process, char *path);

/* The host path of a program, also behind a link of the guest. */
static uint64_t linux_program_path(xxemul_linux_process *process, const char *path, char *host, size_t capacity)
{
    char name[1100];
    uint64_t error;
    if (!linux_copy_string(name, sizeof(name), path)) return linux_error(36);
    error = bsd_follow_links(process, name);
    if (error) return error;
    return linux_host_path(process, name, host, capacity) ? 0 : linux_error(LINUX_ENOENT);
}

static uint64_t linux_exec(xxemul_linux_process *process, int at, uint64_t path_address, uint64_t arguments, uint64_t environment, uint64_t flags)
{
    int fd = -1;
    char path[1024];
    char host_path[1024];
    uint8_t *owned_image = NULL;
    size_t owned_size = 0;
    unsigned error;
    linux_file *file;
    if (process->argument_fault) return linux_error(LINUX_EFAULT);
    if (at && (flags & ~UINT64_C(0x1100)) != 0u) return linux_error(LINUX_EINVAL);
    if (!linux_guest_string(process, path_address, path, sizeof(path))) return linux_error(LINUX_EFAULT);
    if (process->syscall_stats_enabled) fprintf(stderr, "linux exec path=\"%s\" flags=0x%" PRIx64 "\n", path, flags);
    if (at && path[0] == '\0' && (flags & 0x1000u) != 0u) {
        fd = (int)(int32_t)linux_arg(process, 0);
    } else {
        if (path[0] == '\0') return linux_error(LINUX_ENOENT);
        fd = linux_fd_path(path);
    }
    file = linux_fd(process, fd);
    if (file == NULL || !file->open) {
        fd = -1;
        if (strcmp(path, process->self_path) == 0 || strcmp(path, "/proc/self/exe") == 0) {
            owned_image = (uint8_t *)malloc(process->self_size);
            if (owned_image == NULL) return linux_error(LINUX_ENOMEM);
            memcpy(owned_image, process->self_data, process->self_size);
            owned_size = process->self_size;
        } else {
            const uint64_t failed = linux_program_path(process, path, host_path, sizeof(host_path));
            if (failed) return failed;
            owned_image = linux_read_file(host_path, &owned_size);
            if (owned_image == NULL) return linux_error(LINUX_ENOENT);
        }
    }
    linux_clear_exec_vectors(process);
    error = linux_capture_exec_vector(process, arguments, process->exec_argv, &process->exec_argc);
    if (error == 0u) error = linux_capture_exec_vector(process, environment, process->exec_envp, &process->exec_envc);
    if (error != 0u) {
        linux_clear_exec_vectors(process);
        free(owned_image);
        return linux_error(error);
    }
    memcpy(process->exec_path, path, strlen(path) + 1u);
    process->exec_is_at = at;
    process->exec_dirfd = at ? (int)(int32_t)linux_arg(process, 0) : -1;
    process->exec_flags = flags;
    process->exec_owned_image = owned_image;
    process->exec_owned_size = owned_size;
    process->exec_fd = fd < 0 ? -1 : process->fd_table[fd]; /* description index */
    process->exited = 1;
    process->exit_code = 0;
    process->emulator->halted = 1;
    return 0;
}

static uint64_t linux_execve(xxemul_linux_process *process, int at)
{
    const unsigned first = at ? 1u : 0u;
    return linux_exec(process, at, linux_arg(process, first), linux_arg(process, first + 1u), linux_arg(process, first + 2u), at ? linux_arg(process, 4) : 0u);
}

/* ---- Sockets: guest fds over the safe loopback net core (feature 8) --------
 * A socket is a linux_file whose net_sock >= 0. Only AF_INET/AF_UNIX stream and
 * datagram sockets exist, and every address is forced to 127.0.0.1 -- traffic
 * never leaves the emulator. The net core returns negative Linux errno, which
 * maps straight onto linux_error(). */

/* Allocate a guest fd bound to an existing net socket id. */
static uint64_t linux_sock_wrap(xxemul_linux_process *process, int netsock)
{
    int fd;
    linux_file *file;
    if (netsock < 0) return linux_error((unsigned)-netsock);
    fd = linux_new_fd(process);
    if (fd < 0) { xxemul_net_close(process->emulator, netsock); return linux_error(LINUX_EMFILE); }
    file = linux_fd(process, fd);
    if (!file) { xxemul_net_close(process->emulator, netsock); return linux_error(LINUX_EBADF); }
    file->net_sock = netsock;
    return (uint64_t)fd;
}

static uint64_t bsd_sock_mode(xxemul_linux_process *process, uint64_t fd, uint64_t flags)
{
    linux_file *file = process->family && (flags & 0x800u) && fd < LINUX_MAX_FDS ? linux_fd(process, (int)fd) : NULL;
    if (file != NULL) file->status |= 4u; /* O_NONBLOCK */
    return fd;
}

/* The net socket id for a guest fd, or -1 if the fd is not a socket. */
static int linux_net_of(xxemul_linux_process *process, int fd)
{
    linux_file *file = linux_fd(process, fd);
    return (file && file->open) ? file->net_sock : -1;
}

/* Read a guest sockaddr_in: *ip and *port come back in host byte order. AF_INET6 is
 * rejected as unsupported; AF_UNIX/AF_INET resolve to the loopback. */
static int linux_sockaddr_read(xxemul_linux_process *process, uint64_t addr, uint64_t len, uint32_t *ip, uint16_t *port)
{
    uint8_t sa[16];
    uint16_t family;
    if (!addr || len < 4u) { *ip = XXEMUL_NET_LOOPBACK; *port = 0u; return 0; }
    if (len > sizeof(sa)) len = sizeof(sa);
    memset(sa, 0, sizeof(sa));
    if (!linux_guest_read(process, addr, sa, (size_t)len)) return -LINUX_EFAULT;
    family = BSD_GUEST(process) ? sa[1] /* after sa_len */ : (uint16_t)(sa[0] | ((uint16_t)sa[1] << 8)); /* sa_family is host-endian */
    if (family == (process->netbsd || process->openbsd ? 24u : BSD_GUEST(process) ? 28u : 10u)) return -97; /* AF_INET6 -> EAFNOSUPPORT */
    *port = (uint16_t)(((uint16_t)sa[2] << 8) | sa[3]); /* network order */
    *ip = ((uint32_t)sa[4] << 24) | ((uint32_t)sa[5] << 16) | ((uint32_t)sa[6] << 8) | sa[7];
    if (*ip == 0u) *ip = XXEMUL_NET_LOOPBACK;
    return 0;
}

/* Write a guest sockaddr_in from host-order ip/port, honoring the in/out addrlen. */
static int linux_sockaddr_write(xxemul_linux_process *process, uint64_t addr, uint64_t lenp, uint32_t ip, uint16_t port)
{
    uint8_t sa[16];
    uint64_t cap = 16u;
    if (!addr || !lenp) return 0;
    if (!linux_guest_read(process, lenp, &cap, 4u)) return -LINUX_EFAULT;
    cap = (uint32_t)cap;
    memset(sa, 0, sizeof(sa));
    sa[0] = BSD_GUEST(process) ? 16u : 2u; sa[1] = BSD_GUEST(process) ? 2u : 0u; /* AF_INET, on FreeBSD after sa_len */
    sa[2] = (uint8_t)(port >> 8); sa[3] = (uint8_t)port;
    sa[4] = (uint8_t)(ip >> 24); sa[5] = (uint8_t)(ip >> 16);
    sa[6] = (uint8_t)(ip >> 8);  sa[7] = (uint8_t)ip;
    if (cap > sizeof(sa)) cap = sizeof(sa);
    if (cap && !linux_guest_write(process, addr, sa, (size_t)cap)) return -LINUX_EFAULT;
    { uint32_t actual = 16u; if (!linux_guest_write(process, lenp, &actual, 4u)) return -LINUX_EFAULT; }
    return 0;
}

static uint64_t linux_sys_socket(xxemul_linux_process *process, uint64_t domain, uint64_t type, uint64_t protocol)
{
    int base = (int)(type & 0xFFu);
    int netsock;
    uint64_t fd;
    (void)protocol;
    netsock = xxemul_net_open(process->emulator, (int)domain, base);
    if (netsock < 0) return linux_error((unsigned)-netsock);
    if (type & 0x800u) xxemul_net_set_nonblock(process->emulator, netsock, 1); /* SOCK_NONBLOCK */
    fd = linux_sock_wrap(process, netsock);
    return bsd_sock_mode(process, fd, type);
}

static uint64_t linux_sys_bind(xxemul_linux_process *process, int fd, uint64_t addr, uint64_t len)
{
    int s = linux_net_of(process, fd); uint32_t ip; uint16_t port; int r;
    if (s < 0) return linux_error(LINUX_EBADF);
    if ((r = linux_sockaddr_read(process, addr, len, &ip, &port)) < 0) return linux_error((unsigned)-r);
    r = xxemul_net_bind(process->emulator, s, ip, port);
    return r < 0 ? linux_error((unsigned)-r) : 0u;
}

static uint64_t linux_sys_connect(xxemul_linux_process *process, int fd, uint64_t addr, uint64_t len)
{
    int s = linux_net_of(process, fd); uint32_t ip; uint16_t port; int r;
    if (s < 0) return linux_error(LINUX_EBADF);
    if ((r = linux_sockaddr_read(process, addr, len, &ip, &port)) < 0) return linux_error((unsigned)-r);
    r = xxemul_net_connect(process->emulator, s, ip, port);
    return r < 0 ? linux_error((unsigned)-r) : 0u;
}

static uint64_t linux_sys_listen(xxemul_linux_process *process, int fd, uint64_t backlog)
{
    int s = linux_net_of(process, fd); int r;
    if (s < 0) return linux_error(LINUX_EBADF);
    r = xxemul_net_listen(process->emulator, s, (int)backlog);
    return r < 0 ? linux_error((unsigned)-r) : 0u;
}

static uint64_t linux_sys_accept(xxemul_linux_process *process, int fd, uint64_t addr, uint64_t lenp, uint64_t flags)
{
    int s = linux_net_of(process, fd); uint32_t ip = 0; uint16_t port = 0; int accepted;
    if (s < 0) return linux_error(LINUX_EBADF);
    accepted = xxemul_net_accept(process->emulator, s, &ip, &port);
    if (accepted < 0) return linux_error((unsigned)-accepted);
    if (addr) { int w = linux_sockaddr_write(process, addr, lenp, ip, port); if (w < 0) { xxemul_net_close(process->emulator, accepted); return linux_error((unsigned)-w); } }
    if (flags & 0x800u) xxemul_net_set_nonblock(process->emulator, accepted, 1);
    return bsd_sock_mode(process, linux_sock_wrap(process, accepted), flags);
}

static uint64_t linux_sys_sendto(xxemul_linux_process *process, int fd, uint64_t buf, uint64_t len, uint64_t addr, uint64_t alen)
{
    int s = linux_net_of(process, fd); uint8_t *bytes; long sent; uint32_t ip = XXEMUL_NET_LOOPBACK; uint16_t port = 0;
    if (s < 0) return linux_error(LINUX_EBADF);
    if (len > 1024u * 1024u) len = 1024u * 1024u;
    bytes = len ? (uint8_t *)malloc((size_t)len) : (uint8_t *)malloc(1u);
    if (!bytes) return linux_error(LINUX_ENOMEM);
    if (len && !linux_guest_read(process, buf, bytes, (size_t)len)) { free(bytes); return linux_error(LINUX_EFAULT); }
    if (addr) { int r = linux_sockaddr_read(process, addr, alen, &ip, &port); if (r < 0) { free(bytes); return linux_error((unsigned)-r); } sent = xxemul_net_sendto(process->emulator, s, bytes, (size_t)len, ip, port); }
    else sent = xxemul_net_send(process->emulator, s, bytes, (size_t)len);
    free(bytes);
    return sent < 0 ? linux_error((unsigned)-sent) : (uint64_t)sent;
}

static uint64_t linux_sys_recvfrom(xxemul_linux_process *process, int fd, uint64_t buf, uint64_t len, uint64_t addr, uint64_t lenp)
{
    int s = linux_net_of(process, fd); uint8_t *bytes; long got; uint32_t ip = 0; uint16_t port = 0;
    if (s < 0) return linux_error(LINUX_EBADF);
    if (len > 1024u * 1024u) len = 1024u * 1024u;
    bytes = (uint8_t *)malloc(len ? (size_t)len : 1u);
    if (!bytes) return linux_error(LINUX_ENOMEM);
    got = xxemul_net_recvfrom(process->emulator, s, bytes, (size_t)len, &ip, &port);
    if (got > 0 && !linux_guest_write(process, buf, bytes, (size_t)got)) { free(bytes); return linux_error(LINUX_EFAULT); }
    free(bytes);
    if (got < 0) return linux_error((unsigned)-got);
    if (addr) { int w = linux_sockaddr_write(process, addr, lenp, ip, port); if (w < 0) return linux_error((unsigned)-w); }
    return (uint64_t)got;
}

static uint64_t linux_sys_shutdown(xxemul_linux_process *process, int fd, uint64_t how)
{
    int s = linux_net_of(process, fd); int r;
    if (s < 0) return linux_error(LINUX_EBADF);
    r = xxemul_net_shutdown(process->emulator, s, (int)how);
    return r < 0 ? linux_error((unsigned)-r) : 0u;
}

static uint64_t linux_sys_getsockname(xxemul_linux_process *process, int fd, uint64_t addr, uint64_t lenp, int peer)
{
    int s = linux_net_of(process, fd); uint32_t ip = 0; uint16_t port = 0; int r, w;
    if (s < 0) return linux_error(LINUX_EBADF);
    r = peer ? xxemul_net_getpeername(process->emulator, s, &ip, &port) : xxemul_net_getsockname(process->emulator, s, &ip, &port);
    if (r < 0) return linux_error((unsigned)-r);
    w = linux_sockaddr_write(process, addr, lenp, ip, port);
    return w < 0 ? linux_error((unsigned)-w) : 0u;
}

/* setsockopt/getsockopt: accepted and reported benign. SO_ERROR reads back 0. */
static uint64_t linux_sys_setsockopt(xxemul_linux_process *process, int fd)
{
    return linux_net_of(process, fd) < 0 ? linux_error(LINUX_EBADF) : 0u;
}
static uint64_t linux_sys_getsockopt(xxemul_linux_process *process, int fd, uint64_t optval, uint64_t optlenp)
{
    uint32_t zero = 0, cap = 4;
    if (linux_net_of(process, fd) < 0) return linux_error(LINUX_EBADF);
    if (optlenp && linux_guest_read(process, optlenp, &cap, 4u)) {
        if (cap > 4u) cap = 4u;
        if (optval && cap && !linux_guest_write(process, optval, &zero, cap)) return linux_error(LINUX_EFAULT);
        if (!linux_guest_write(process, optlenp, &cap, 4u)) return linux_error(LINUX_EFAULT);
    }
    return 0u;
}

/* i386 socketcall(call, args): args is a guest pointer to packed 32-bit words. */
static uint64_t linux_socketcall(xxemul_linux_process *process, uint64_t call, uint64_t argp)
{
    uint32_t a[6];
    unsigned i;
    for (i = 0u; i < 6u; ++i) {
        uint32_t v = 0;
        if (argp) linux_guest_read(process, argp + (uint64_t)i * 4u, &v, 4u);
        a[i] = v;
    }
    switch (call) {
        case 1: return linux_sys_socket(process, a[0], a[1], a[2]);
        case 2: return linux_sys_bind(process, (int)a[0], a[1], a[2]);
        case 3: return linux_sys_connect(process, (int)a[0], a[1], a[2]);
        case 4: return linux_sys_listen(process, (int)a[0], a[1]);
        case 5: return linux_sys_accept(process, (int)a[0], a[1], a[2], 0);
        case 6: return linux_sys_getsockname(process, (int)a[0], a[1], a[2], 0);
        case 7: return linux_sys_getsockname(process, (int)a[0], a[1], a[2], 1);
        case 9: return linux_sys_sendto(process, (int)a[0], a[1], a[2], 0, 0);      /* send */
        case 10: return linux_sys_recvfrom(process, (int)a[0], a[1], a[2], 0, 0);   /* recv */
        case 11: return linux_sys_sendto(process, (int)a[0], a[1], a[2], a[4], a[5]);
        case 12: return linux_sys_recvfrom(process, (int)a[0], a[1], a[2], a[4], a[5]);
        case 13: return linux_sys_shutdown(process, (int)a[0], a[1]);
        case 14: return linux_sys_setsockopt(process, (int)a[0]);
        case 15: return linux_sys_getsockopt(process, (int)a[0], a[3], a[4]);
        case 18: return linux_sys_accept(process, (int)a[0], a[1], a[2], a[3]);     /* accept4 */
        default: return linux_error(LINUX_EINVAL);
    }
}

static uint64_t linux_dispatch_amd64(xxemul_linux_process *process, uint32_t number)
{
    uint64_t a = linux_arg(process, 0);
    uint64_t b = linux_arg(process, 1);
    uint64_t c = linux_arg(process, 2);
    uint64_t d = linux_arg(process, 3);
    uint64_t result;
    char path[1024];
    linux_file *file;
    switch (number) {
        case 0: return linux_read(process, (int)a, b, c);
        case 1: return linux_write(process, (int)a, b, c);
        case 16: return linux_ioctl(process, (int)a, b, c);
        case 2:
        case 257:
            if (!linux_guest_string(process, number == 257 ? b : a, path, sizeof(path))) return linux_error(LINUX_EFAULT);
            return linux_open(process, path, number == 257 ? c : b, 0);
        case 3: return linux_close(process, (int)a);
        case 4:
        case 6: return linux_stat(process, a, b);
        case 5: return linux_fstat(process, (int)a, b);
        case 8: return linux_lseek(process, (int)a, (int64_t)b, c);
        case 9: return linux_mmap(process, a, b, d, (int)(int64_t)linux_arg(process, 4), linux_arg(process, 5));
        case 10: return 0; /* page permissions are not enforced by flat memory */
        case 11: return linux_munmap(process, a, b);
        case 12: return linux_brk(process, a);
        case 18: return linux_file_write(process, (int)a, b, c, d, 0);
        case 20: return linux_writev(process, (int)a, b, c);
        case 26: return 0; /* shared mappings are synchronized on every write */
        case 32: return linux_dup(process, (int)a, -1, 0, 0);
        case 33: return linux_dup(process, (int)a, (int)b, 2, 0);
        case 292: return linux_dup(process, (int)a, (int)b, 3, c);
        case 59: return linux_execve(process, 0);
        case 60:
        case 231:
            process->exited = 1;
            process->exit_code = (int)(a & 255u);
            process->emulator->halted = 1;
            return 0;
        case 77:
            file = linux_fd(process, (int)a);
            if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
            if (!file->writable) return linux_error(LINUX_EACCES);
            if (b > LINUX_MAX_FILE) return linux_error(LINUX_EFBIG);
            if (!linux_file_reserve(file, (size_t)b)) return linux_error(LINUX_ENOMEM);
            file->size = (size_t)b;
            file->dirty = file->host_path[0] != '\0';
            linux_file_changed(process, file);
            return 0;
        case 89: return linux_readlink(process, a, b, c);
        case 158:
            if (a == 0x1002u) {
                process->fs_base = b;
                return 0;
            }
            if (a == 0x1001u) {
                process->gs_base = b;
                return 0;
            }
            if (a == 0x1003u || a == 0x1004u)
                return linux_guest_store(process, b, 8u, a == 0x1003u ? process->fs_base : process->gs_base) ? 0 : linux_error(LINUX_EFAULT);
            return linux_error(LINUX_EINVAL);
        case 262:
            if (d & 0x1000u) {
                if (!linux_guest_string(process, b, path, sizeof(path))) return linux_error(LINUX_EFAULT);
                if (path[0] == '\0') return linux_fstat(process, (int)a, c);
            }
            return linux_stat(process, b, c);
        case 267: return linux_readlink(process, b, c, d);
        case 319: return linux_open(process, "", 0, 1);
        case 322: return linux_execve(process, 1);
        case 332: return linux_statx(process);
        case 13: return linux_rt_sigaction(process, a, b, c); /* rt_sigaction */
        case 15: return linux_rt_sigreturn(process);          /* rt_sigreturn */
        case 72: return linux_fcntl(process, (int)a, b, c);   /* fcntl */
        case 14:
        case 21:
        case 218:
        case 273:
        case 302:
        case 334: return 0;
        case 228: return linux_guest_store(process, b, 8u, 0) && linux_guest_store(process, b + 8u, 8u, 0) ? 0 : linux_error(LINUX_EFAULT);
        case 318:
            if (b > 4096u) return linux_error(LINUX_EINVAL);
            if (b != 0u) {
                uint8_t bytes[4096];
                memset(bytes, 0x5au, (size_t)b);
                if (!linux_guest_write(process, a, bytes, (size_t)b)) return linux_error(LINUX_EFAULT);
            }
            return b;
        case 41: return linux_sys_socket(process, a, b, c);          /* socket */
        case 42: return linux_sys_connect(process, (int)a, b, c);     /* connect */
        case 43: return linux_sys_accept(process, (int)a, b, c, 0);   /* accept */
        case 288: return linux_sys_accept(process, (int)a, b, c, d);  /* accept4 */
        case 44: return linux_sys_sendto(process, (int)a, b, c, linux_arg(process, 4), linux_arg(process, 5));
        case 45: return linux_sys_recvfrom(process, (int)a, b, c, linux_arg(process, 4), linux_arg(process, 5));
        case 48: return linux_sys_shutdown(process, (int)a, b);       /* shutdown */
        case 49: return linux_sys_bind(process, (int)a, b, c);        /* bind */
        case 50: return linux_sys_listen(process, (int)a, b);         /* listen */
        case 51: return linux_sys_getsockname(process, (int)a, b, c, 0);
        case 52: return linux_sys_getsockname(process, (int)a, b, c, 1);
        case 54: return linux_sys_setsockopt(process, (int)a);        /* setsockopt */
        case 55: return linux_sys_getsockopt(process, (int)a, d, linux_arg(process, 4));
        default: result = linux_error(LINUX_ENOSYS); return result;
    }
}

static uint64_t linux_dispatch_i386(xxemul_linux_process *process, uint32_t number)
{
    uint64_t a = linux_arg(process, 0);
    uint64_t b = linux_arg(process, 1);
    uint64_t c = linux_arg(process, 2);
    uint64_t d = linux_arg(process, 3);
    char path[1024];
    linux_file *file;
    uint64_t value;
    switch (number) {
        case 1:
        case 252:
            process->exited = 1;
            process->exit_code = (int)(a & 255u);
            process->emulator->halted = 1;
            return 0;
        case 3: return linux_read(process, (int)a, b, c);
        case 4: return linux_write(process, (int)a, b, c);
        case 54: return linux_ioctl(process, (int)a, b, c);
        case 5:
        case 295:
            if (!linux_guest_string(process, number == 295 ? b : a, path, sizeof(path))) return linux_error(LINUX_EFAULT);
            return linux_open(process, path, number == 295 ? c : b, 0);
        case 6: return linux_close(process, (int)a);
        case 11: return linux_execve(process, 0);
        case 19: return linux_lseek(process, (int)a, (int32_t)b, c);
        case 41: return linux_dup(process, (int)a, -1, 0, 0);
        case 63: return linux_dup(process, (int)a, (int)b, 2, 0);
        case 45: return linux_brk(process, a);
        case 85: return linux_readlink(process, a, b, c);
        case 90: {
            uint64_t args[6];
            unsigned index;
            for (index = 0; index < 6u; ++index) {
                if (!linux_guest_value(process, a + index * 4u, 4u, &args[index])) return linux_error(LINUX_EFAULT);
            }
            return linux_mmap(process, args[0], args[1], args[3], (int)(int32_t)args[4], args[5]);
        }
        case 91: return linux_munmap(process, a, b);
        case 93:
        case 194:
            file = linux_fd(process, (int)a);
            if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
            if (!file->writable) return linux_error(LINUX_EACCES);
            if (b > LINUX_MAX_FILE || !linux_file_reserve(file, (size_t)b)) return linux_error(LINUX_EFBIG);
            file->size = (size_t)b;
            file->dirty = file->host_path[0] != '\0';
            linux_file_changed(process, file);
            return 0;
        case 125: return 0;
        case 140: {
            uint64_t whence = linux_arg(process, 4);
            if (process->argument_fault) return linux_error(LINUX_EFAULT);
            value = linux_lseek(process, (int)a, (int64_t)((b << 32) | c), whence);
            if ((int64_t)value < 0) return value;
            return linux_guest_store(process, d, 8u, value) ? 0 : linux_error(LINUX_EFAULT);
        }
        case 144: return 0;
        case 146: return linux_writev(process, (int)a, b, c);
        case 175:
        case 174:
        case 258:
        case 311:
        case 33: return 0;
        case 181: return linux_file_write(process, (int)a, b, c, ((uint64_t)linux_arg(process, 4) << 32) | d, 0);
        case 192: return linux_mmap(process, a, b, d, (int)(int32_t)linux_arg(process, 4), linux_arg(process, 5) * LINUX_PAGE);
        case 195:
        case 196: return linux_stat(process, a, b);
        case 197: return linux_fstat(process, (int)a, b);
        case 243: {
            uint64_t descriptor = a;
            uint64_t entry, base;
            if (!linux_guest_value(process, descriptor, 4u, &entry) || !linux_guest_value(process, descriptor + 4u, 4u, &base)) return linux_error(LINUX_EFAULT);
            if (entry == UINT32_MAX) entry = 6u;
            if (entry < 6u || entry > 8u) return linux_error(LINUX_EINVAL);
            if (!linux_guest_store(process, descriptor, 4u, entry)) return linux_error(LINUX_EFAULT);
            process->tls_base[entry - 6u] = base;
            return 0;
        }
        case 305: return linux_readlink(process, b, c, d);
        case 356: return linux_open(process, "", 0, 1);
        case 358: return linux_execve(process, 1);
        case 383: return linux_statx(process);
        default: return linux_error(LINUX_ENOSYS);
    }
}

/* Reuse the service implementations above, translating ABI syscall numbers
 * only. Register extraction remains tied to the guest architecture. */
static uint64_t linux_dispatch_arm32(xxemul_linux_process *process, uint32_t number)
{
    uint64_t a = linux_arg(process, 0), b = linux_arg(process, 1);
    uint64_t c = linux_arg(process, 2);
    process->legacy_stat = number >= 106u && number <= 108u;
    switch (number) {
        case 54: return linux_ioctl(process, (int)a, b, c);
        case 1:
        case 3:
        case 4:
        case 5:
        case 6:
        case 11:
        case 19:
        case 33:
        case 41:
        case 45:
        case 63:
        case 85:
        case 91:
        case 93:
        case 125:
        case 140:
        case 144:
        case 146:
        case 174:
        case 175:
        case 192:
        case 195:
        case 196:
        case 197: return linux_dispatch_i386(process, number);
        case 106:
        case 107: return linux_stat(process, a, b);
        case 108: return linux_fstat(process, (int)a, b);
        case 20:
        case 64:
        case 224: return 1000; /* stable process identities */
        case 24:
        case 47:
        case 49:
        case 50:
        case 199:
        case 200:
        case 201:
        case 202: return 0;
        case 67:
        case 118:
        case 126:
        case 148:
        case 256:
        case 338:
        case 369:
        case 0xf0002: return 0; /* cacheflush: instruction memory is coherent */
        case 0xf0005: /* set_tls: TPIDRURO, which the program only reads */
            process->emulator->arm_thread_pointer = (uint32_t)a;
            process->emulator->arm_thread_pointer_valid = 1u;
            return 0;
        case 0xf0006: return process->emulator->arm_thread_pointer_valid ? (uint32_t)process->emulator->arm_thread_pointer : 0; /* get_tls */
        case 181: {
            /* EABI aligns a 64-bit syscall argument to an even register pair. */
            uint64_t offset = linux_arg(process, 4) | linux_arg(process, 5) << 32;
            return linux_file_write(process, (int)a, b, c, offset, 0);
        }
        case 194: {
            uint64_t length = c | linux_arg(process, 3) << 32;
            linux_file *file = linux_fd(process, (int)a);
            if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
            if (!file->writable) return linux_error(LINUX_EACCES);
            if (length > LINUX_MAX_FILE || !linux_file_reserve(file, (size_t)length)) return linux_error(LINUX_EFBIG);
            file->size = (size_t)length;
            file->dirty = file->host_path[0] != '\0';
            linux_file_changed(process, file);
            return 0;
        }
        case 248: return linux_dispatch_i386(process, 1);
        case 263: return linux_guest_store(process, b, 4, 0) && linux_guest_store(process, b + 4, 4, 0) ? 0 : linux_error(LINUX_EFAULT);
        case 322: return linux_dispatch_i386(process, 295);
        case 327: return linux_dispatch_amd64(process, 262);
        case 332: return linux_dispatch_i386(process, 305);
        case 384: return linux_dispatch_amd64(process, 318);
        case 385: return linux_dispatch_i386(process, 356);
        case 387: return linux_dispatch_i386(process, 358);
        case 397: return linux_statx(process);
        default: return linux_error(LINUX_ENOSYS);
    }
}

static uint64_t linux_dispatch_arm64(xxemul_linux_process *process, uint32_t number)
{
    uint32_t service;
    switch (number) {
        case 29: return linux_ioctl(process, (int)linux_arg(process, 0), linux_arg(process, 1), linux_arg(process, 2));
        case 23: service = 32; break;  /* dup */
        case 24: service = 292; break; /* dup3 */
        case 46: service = 77; break;
        case 48: return 0;
        case 56: service = 257; break;
        case 57: service = 3; break;
        case 62: service = 8; break;
        case 63: service = 0; break;
        case 64: service = 1; break;
        case 66: service = 20; break;
        case 68: service = 18; break;
        case 78: service = 267; break;
        case 79: service = 262; break;
        case 80: service = 5; break;
        case 82:
        case 83:
        case 96:
        case 99: return 0;
        case 93:
        case 94: service = 60; break;
        case 113: service = 228; break;
        case 134: service = 13; break;
        case 135: service = 14; break;
        case 172:
        case 173:
        case 178: return 1000;
        case 174:
        case 175:
        case 176:
        case 177: return 0;
        case 214: service = 12; break;
        case 215: service = 11; break;
        case 221: service = 59; break;
        case 222: service = 9; break;
        case 226: service = 10; break;
        case 227: service = 26; break;
        case 261: service = 302; break;
        case 278: service = 318; break;
        case 279: service = 319; break;
        case 281: service = 322; break;
        case 291: return linux_statx(process);
        case 293: service = 334; break;
        default: return linux_error(LINUX_ENOSYS);
    }
    return linux_dispatch_amd64(process, service);
}

static uint64_t linux_mips_mmap(xxemul_linux_process *process, int pages)
{
    uint64_t flags = linux_arg(process, 3);
    uint64_t offset = linux_arg(process, 5);
    int fd = (int)(int32_t)linux_arg(process, 4);
    if (process->argument_fault) return linux_error(LINUX_EFAULT);
    /* MIPS MAP_ANONYMOUS is 0x800; the shared mapper uses generic 0x20. */
    flags = (flags & ~UINT64_C(0x820)) | ((flags & 0x800u) ? 0x20u : 0u);
    return linux_mmap(process, linux_arg(process, 0), linux_arg(process, 1), flags, fd, pages ? offset * LINUX_PAGE : offset);
}

static uint64_t linux_dispatch_mips32(xxemul_linux_process *process, uint32_t number)
{
    uint32_t service;
    uint64_t a = linux_arg(process, 0), b = linux_arg(process, 1);
    if (number < 4000u) return linux_error(LINUX_ENOSYS);
    number -= 4000u;
    process->legacy_stat = number >= 106u && number <= 108u;
    switch (number) {
        case 54: return linux_ioctl(process, (int)a, b, linux_arg(process, 2));
        case 1:
        case 3:
        case 4:
        case 5:
        case 6:
        case 11:
        case 19:
        case 33:
        case 41:
        case 45:
        case 63:
        case 85:
        case 91:
        case 93:
        case 125:
        case 140:
        case 144:
        case 146: service = number; break;
        case 20:
        case 64:
        case 222: return 1000;
        case 24:
        case 47:
        case 49:
        case 50: return 0;
        case 67:
        case 118:
        case 126:
        case 147:
        case 148:
        case 152:
        case 194:
        case 195:
        case 252:
        case 309:
        case 338: return 0;
        case 90: return linux_mips_mmap(process, 0);
        case 106:
        case 107: return linux_stat(process, a, b);
        case 108: return linux_fstat(process, (int)a, b);
        case 201: {
            uint64_t low = linux_arg(process, process->big_endian ? 5 : 4);
            uint64_t high = linux_arg(process, process->big_endian ? 4 : 5);
            if (process->argument_fault) return linux_error(LINUX_EFAULT);
            return linux_file_write(process, (int)a, b, linux_arg(process, 2), (high << 32) | low, 0);
        }
        case 210: return linux_mips_mmap(process, 1);
        case 212: {
            uint64_t low = linux_arg(process, process->big_endian ? 3 : 2);
            uint64_t high = linux_arg(process, process->big_endian ? 2 : 3);
            uint64_t length = (high << 32) | low;
            linux_file *file = linux_fd(process, (int)a);
            if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
            if (!file->writable) return linux_error(LINUX_EACCES);
            if (length > LINUX_MAX_FILE || !linux_file_reserve(file, (size_t)length)) return linux_error(LINUX_EFBIG);
            file->size = (size_t)length;
            file->dirty = file->host_path[0] != '\0';
            linux_file_changed(process, file);
            return 0;
        }
        case 213:
        case 214: return linux_stat(process, a, b);
        case 215: return linux_fstat(process, (int)a, b);
        case 246: service = 1; break;
        case 283: process->emulator->mips_thread_pointer = (uint32_t)a; return 0; /* set_thread_area */
        case 263: return linux_guest_store(process, b, 4, 0) && linux_guest_store(process, b + 4, 4, 0) ? 0 : linux_error(LINUX_EFAULT);
        case 288: service = 295; break;
        case 293: return linux_dispatch_amd64(process, 262);
        case 298: service = 305; break;
        case 353: return linux_dispatch_amd64(process, 318);
        case 354: service = 356; break;
        case 356: service = 358; break;
        case 366: return linux_statx(process);
        default: return linux_error(LINUX_ENOSYS);
    }
    return linux_dispatch_i386(process, service);
}

static uint64_t linux_dispatch_mips64(xxemul_linux_process *process, uint32_t number)
{
    uint32_t service;
    if (number < 5000u || number >= 6000u) return linux_error(LINUX_ENOSYS);
    number -= 5000u;
    switch (number) {
        case 15: return linux_ioctl(process, (int)linux_arg(process, 0), linux_arg(process, 1), linux_arg(process, 2));
        case 0:
        case 1:
        case 2:
        case 3:
        case 4:
        case 5:
        case 6:
        case 8:
        case 10:
        case 11:
        case 12:
        case 13:
        case 14: service = number; break;
        case 9:
            if (linux_arg(process, 5) & (LINUX_PAGE - 1u)) return linux_error(LINUX_EINVAL);
            return linux_mips_mmap(process, 0);
        case 16: return linux_pread(process, (int)linux_arg(process, 0), linux_arg(process, 1), linux_arg(process, 2), linux_arg(process, 3));
        case 17:
            if (linux_arg(process, 3) > INT64_MAX) return linux_error(LINUX_EINVAL);
            service = 18;
            break;
        case 18: return linux_readv(process, (int)linux_arg(process, 0), linux_arg(process, 1), linux_arg(process, 2));
        case 19: service = 20; break;
        case 20: service = 21; break;
        case 23: return 0;
        case 25: service = 26; break;
        case 31: service = 32; break;
        case 32: service = 33; break;
        case 38:
        case 108:
        case 178:
        case 212: return 1000;
        case 57: service = 59; break;
        case 58:
        case 205: service = 60; break;
        case 75: service = 77; break;
        case 87: service = 89; break;
        case 94:
            if (!linux_arg(process, 0)) return 0;
            return linux_guest_store(process, linux_arg(process, 0), 8u, 0) && linux_guest_store(process, linux_arg(process, 0) + 8u, 8u, 0) ? 0
                                                                                                                                             : linux_error(LINUX_EFAULT);
        case 102: return linux_socketcall(process, linux_arg(process, 0), linux_arg(process, 1)); /* socketcall */
        case 100:
        case 105:
        case 106: return 0;
        case 222: service = 228; break;
        case 242: process->emulator->mips_thread_pointer = linux_arg(process, 0); return 0; /* set_thread_area */
        case 247: service = 257; break;
        case 252: service = 262; break;
        case 257: service = 267; break;
        case 259: return 0;
        case 297: service = 302; break;
        case 313: service = 318; break;
        case 314: service = 319; break;
        case 316: service = 322; break;
        case 326: return linux_statx(process);
        case 327: service = 334; break;
        default: return linux_error(LINUX_ENOSYS);
    }
    return linux_dispatch_amd64(process, service);
}

/* FreeBSD rounds mprotect's address down and its end up, and skips holes
 * while protecting existing mappings. Permissions remain advisory here. */
static uint64_t freebsd_mprotect(uint64_t address, uint64_t length, int wide)
{
    uint64_t size, page_offset = address & (LINUX_PAGE - 1u);
    address -= page_offset;
    uint64_t limit = wide ? UINT64_MAX : UINT32_MAX;
    if (length > limit - page_offset || length + page_offset > UINT64_MAX - (LINUX_PAGE - 1u)) return linux_error(LINUX_EINVAL);
    size = linux_align_up(length + page_offset, LINUX_PAGE);
    if (size > limit - address) return linux_error(LINUX_EINVAL);
    return 0;
}

/* FreeBSD serial device nodes: /dev/cuauN and /dev/ttyuN (uart(4)), plus the
 * legacy /dev/cuaaN and /dev/ttydN (sio(4)). Returns the 0-based COM index. */
static int freebsd_comm_device(const char *guest)
{
    static const char *const prefixes[] = {"/dev/cuau", "/dev/ttyu", "/dev/cuaa", "/dev/ttyd", "/dev/tty0", "/dev/dty0" /* NetBSD */};
    unsigned i;
    if (guest == NULL) return -1;
    for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
        size_t len = strlen(prefixes[i]);
        if (strncmp(guest, prefixes[i], len) == 0 && guest[len] >= '0' && guest[len] <= '9' && guest[len + 1u] == '\0')
            return guest[len] - '0' < 4 ? guest[len] - '0' : -1;
    }
    return -1;
}

/* ioctl on a FreeBSD serial handle. Request codes are the _IOR/_IOW-encoded
 * <sys/ttycom.h> values (termios is 44 bytes: 4 flags + c_cc[20] + two speeds). */
static uint64_t freebsd_ioctl(xxemul_linux_process *process, int fd, uint64_t request, uint64_t arg)
{
    linux_file *file = linux_fd(process, fd);
    if (file == NULL) {
        if (linux_stdio(process, fd) >= 0) return linux_console_ioctl(process, request, arg);
        return linux_error(LINUX_EBADF);
    }
    if (!file->open) return linux_error(LINUX_EBADF);
    if (BSD_LOCAL_FILE(file)) return bsd_local_ioctl(process, file, (uint32_t)request, arg);
    if (file->comm_port < 0) return linux_error(LINUX_ENOTTY);
    switch (request & 0xFFFFFFFFu) {
        case 0x402C7413u: /* TIOCGETA: hand back the stored termios. */
            return linux_guest_write(process, arg, file->comm_termios, 44u) ? 0u : linux_error(LINUX_EFAULT);
        case 0x802C7414u: case 0x802C7415u: case 0x802C7416u: /* TIOCSETA / TIOCSETAW / TIOCSETAF */
            return linux_guest_read(process, arg, file->comm_termios, 44u) ? 0u : linux_error(LINUX_EFAULT);
        case 0x4004746Au: { /* TIOCMGET: modem input lines from the UART MSR. */
            unsigned msr = xxemul_serial_modem_status(process->emulator, (unsigned)file->comm_port);
            uint32_t bits = 0u;
            if (msr & 0x10u) bits |= 0x020u; /* TIOCM_CTS */
            if (msr & 0x20u) bits |= 0x100u; /* TIOCM_DSR */
            if (msr & 0x40u) bits |= 0x080u; /* TIOCM_RI  */
            if (msr & 0x80u) bits |= 0x040u; /* TIOCM_DCD */
            return linux_guest_store(process, arg, 4u, bits) ? 0u : linux_error(LINUX_EFAULT);
        }
        case 0x8004746Bu: case 0x8004746Cu: case 0x8004746Du: /* TIOCMBIC / TIOCMBIS / TIOCMSET */
            return 0u;
        case 0x4004667Fu: { /* FIONREAD: bytes waiting in the receive queue. */
            uint32_t n = xxemul_serial_rx_count(process->emulator, (unsigned)file->comm_port);
            return linux_guest_store(process, arg, 4u, n) ? 0u : linux_error(LINUX_EFAULT);
        }
        case 0x80047410u: { /* TIOCFLUSH: drain RX when flushing input (FREAD) or everything. */
            uint64_t which = 0u; uint8_t tmp[64];
            (void)linux_guest_value(process, arg, 4u, &which);
            if (which == 0u || (which & 1u)) while (xxemul_serial_read(process->emulator, (unsigned)file->comm_port, tmp, sizeof(tmp))) {}
            return 0u;
        }
        default:
            return linux_error(LINUX_ENOTTY);
    }
}

/* FreeBSD/i386 INT80 uses EAX plus stack words after a dummy return PC.
 * SYS_syscall(0) adds one syscall-number word; __syscall(198) adds a quad.
 * The compat6 mmap(197) ABI includes an explicit pad before off_t. */
/* FreeBSD sigaction(2): struct sigaction is { sa_handler; int sa_flags;
 * sigset_t sa_mask } with no restorer (the kernel owns the trampoline). */
static uint64_t freebsd_sigaction(xxemul_linux_process *process, uint64_t sig, uint64_t act, uint64_t oact)
{
    uint64_t handler, flags, mask;
    unsigned width = process->is_64 ? 8u : 4u;
    if (sig > 63u && sig <= 128u) return 0; /* real-time signals are not modelled */
    if (sig < 1u || sig >= LINUX_NSIG || (act && (sig == 9u || sig == 17u))) return linux_error(LINUX_EINVAL); /* KILL, STOP */
    if (oact) {
        if (!linux_guest_store(process, oact, width, process->sigaction_table[sig].handler) ||
            !linux_guest_store(process, oact + width, 4u, process->sigaction_table[sig].flags) ||
            !linux_guest_store(process, oact + width + 4u, 8u, process->sigaction_table[sig].mask) ||
            !linux_guest_store(process, oact + width + 12u, 8u, 0))
            return linux_error(LINUX_EFAULT);
    }
    if (act) {
        if (!linux_guest_value(process, act, width, &handler) ||
            !linux_guest_value(process, act + width, 4u, &flags) ||
            !linux_guest_value(process, act + width + 4u, 8u, &mask))
            return linux_error(LINUX_EFAULT);
        process->sigaction_table[sig].handler = handler;
        process->sigaction_table[sig].flags = flags;
        process->sigaction_table[sig].restorer = 0;
        process->sigaction_table[sig].mask = mask;
    }
    return 0u;
}

/* FreeBSD sigreturn(2) takes an explicit ucontext pointer and restores from its
 * uc_mcontext (FreeBSD amd64 field order; uc_mcontext sits 16 bytes in). */
static uint64_t freebsd_rt_sigreturn(xxemul_linux_process *process, uint64_t ucp)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr;
    uint64_t mctx = ucp + 16u, v = 0;
    unsigned error = freebsd_avx_restore(process, mctx);
    if (error) return linux_error(error);
#define FREEBSD_MC(off) (linux_guest_value(process, mctx + (off), 8u, &v) ? v : 0u)
    g[XXEMUL_X86_RDI] = FREEBSD_MC(8u);
    g[XXEMUL_X86_RSI] = FREEBSD_MC(16u);
    g[XXEMUL_X86_RDX] = FREEBSD_MC(24u);
    g[XXEMUL_X86_RCX] = FREEBSD_MC(32u);
    g[XXEMUL_X86_R8]  = FREEBSD_MC(40u);
    g[XXEMUL_X86_R9]  = FREEBSD_MC(48u);
    g[XXEMUL_X86_RAX] = FREEBSD_MC(56u);
    g[XXEMUL_X86_RBX] = FREEBSD_MC(64u);
    g[XXEMUL_X86_RBP] = FREEBSD_MC(72u);
    g[XXEMUL_X86_R10] = FREEBSD_MC(80u);
    g[XXEMUL_X86_R11] = FREEBSD_MC(88u);
    g[XXEMUL_X86_R12] = FREEBSD_MC(96u);
    g[XXEMUL_X86_R13] = FREEBSD_MC(104u);
    g[XXEMUL_X86_R14] = FREEBSD_MC(112u);
    g[XXEMUL_X86_R15] = FREEBSD_MC(120u);
    e->x86.ip         = FREEBSD_MC(160u);
    e->x86.flags      = FREEBSD_MC(176u);
    g[XXEMUL_X86_RSP] = FREEBSD_MC(184u);
#undef FREEBSD_MC
    if (linux_guest_value(process, mctx + 224u + 24u, 4u, &v) && v <= 0xffffu) e->x86_mxcsr = (uint32_t)v;
    linux_guest_read(process, mctx + 224u + 160u, e->x86.xmm, sizeof(e->x86.xmm));
    if (linux_guest_value(process, ucp, 8u, &v)) process->threads[process->thread_current].sigmask = v;
    e->dos_context_transfer = 1u;
    process->threads[process->thread_current].in_signal = 0;
    process->signal_return = 1;
    return g[XXEMUL_X86_RAX];
}

/* The next of a repeatable sequence: a guest run gives the same result every time. */
static uint64_t freebsd_random(xxemul_linux_process *process)
{
    uint64_t z = process->bsd_random += UINT64_C(0x9e3779b97f4a7c15);
    z = (z ^ z >> 30) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ z >> 27) * UINT64_C(0x94d049bb133111eb);
    return z ^ z >> 31;
}

#include "xxemul_freebsd.inc"
#include "xxemul_bsd_processes.inc"
#include "xxemul_netbsd.inc"
#include "xxemul_openbsd.inc"
#include "xxemul_bsd_local.inc"
#include "xxemul_linux_processes.inc"

static uint64_t freebsd_dispatch(xxemul_linux_process *process, uint32_t number)
{
    xxemul *cpu = process->emulator;
    freebsd_thread *self = freebsd_self(process);
    int arm = cpu->arch == XXEMUL_ARCH_ARM;
    int arm32 = arm && !process->is_64;
    unsigned registers = arm ? (arm32 ? 4u : 8u) : (process->is_64 ? 6u : 0u);
    unsigned width = process->is_64 ? 8u : 4u;
    unsigned first = 0, count, index;
    uint64_t sp = arm ? cpu->arm.sp : cpu->x86.gpr[XXEMUL_X86_RSP];
    uint64_t limit = process->is_64 ? UINT64_MAX : UINT32_MAX;
    uint64_t *args = process->freebsd_arguments;
    uint64_t value, offset;
    memset(args, 0, sizeof(process->freebsd_arguments));
    self->sigwait = 0;
    self->plain_error = 0;
    if (self->mask_saved) { /* sigsuspend ended without a handler */
        self->sigmask = self->saved_mask;
        self->mask_saved = 0;
    }
    /* SYS_syscall consumes a word, __syscall consumes a quad. i386 starts
     * on the stack, ARM starts at R0/X0, and amd64 starts at RDI. */
    if (number == 0 || number == 198) {
        first = number == 198 && !process->is_64 ? 2u : 1u;
        if (arm) value = cpu->arm.gpr[0];
        else if (process->is_64) value = linux_arg(process, 0);
        else if (sp > UINT32_MAX - 7u || !linux_guest_value(process, sp + 4, 4, &value)) return linux_error(LINUX_EFAULT);
        number = (uint32_t)value;
    }
    switch (number) {
        case 1:
        case 417: /* sigreturn(ucp) */
        case 6: count = 1; break;
        case 3:
        case 4:
        case 5:
        case 54:
        case 74:
        case 92:  /* fcntl(fd, cmd, arg) */
        case 416: /* sigaction(sig, act, oact) */
        case 121: count = 3; break;
        case 20: count = 0; break;
        case 73: count = 2; break;
        case 197:
            if (arm || process->is_64) return linux_error(LINUX_ENOSYS);
            count = 8;
            break;
        /* ARM EABI aligns off_t to an even register-sized slot. */
        case 477: count = process->is_64 ? 6 : arm32 ? 8 : 7; break;
        case 199:
            if (arm || process->is_64) return linux_error(LINUX_ENOSYS);
            count = 5;
            break;
        case 478:
            if (!arm && !process->is_64) return linux_error(LINUX_ENOSYS);
            count = arm32 ? 5 : 3;
            break;
        case 106: /* listen(s, backlog) */
        case 134: count = 2; break; /* shutdown(s, how) */
        case 97:  /* socket(domain, type, protocol) */
        case 98:  /* connect(s, name, namelen) */
        case 104: /* bind(s, name, namelen) */
        case 30:  /* accept(s, name, anamelen) */
        case 32:  /* getsockname(fdes, asa, alen) */
        case 31: count = 3; break; /* getpeername(fdes, asa, alen) */
        case 541: count = 4; break; /* accept4(s, name, anamelen, flags) */
        case 29:  /* recvfrom(s, buf, len, flags, from, fromlenaddr) */
        case 133: count = 6; break; /* sendto(s, buf, len, flags, to, tolen) */
        case 105: /* setsockopt(s, level, name, val, valsize) */
        case 118: count = 5; break; /* getsockopt(s, level, name, val, avalsize) */
        default: {
            int extra = freebsd_extra_count(process, number);
            if (extra < 0) {
                if (process->syscall_stats_enabled) fprintf(stderr, "freebsd: system call %u is not there\n", number);
                return linux_error(LINUX_ENOSYS);
            }
            count = (unsigned)extra;
            break;
        }
    }
    for (index = 0; index < count; ++index) {
        unsigned slot = index + first;
        if (slot < registers) {
            args[index] = arm ? cpu->arm.gpr[slot] & limit : linux_arg(process, slot);
        } else {
            /* x86 skips the saved return PC. ARM has LR and spills at SP. */
            uint64_t delta = (slot - registers + (arm ? 0u : 1u)) * width;
            if (sp > limit - delta - (width - 1u) || !linux_guest_value(process, sp + delta, width, &args[index]))
                return linux_error(LINUX_EFAULT);
        }
    }
    switch (number) {
        case 1:
            process->exited = 1;
            process->exit_code = (int)(args[0] & 255u);
            process->emulator->halted = 1;
            return 0;
        case 3: return bsd_read(process, (int)(int32_t)args[0], args[1], args[2], 0);
        case 4: return bsd_write(process, (int)(int32_t)args[0], args[1], args[2], 0);
        case 5:
            value = bsd_open_terminal(process, args[0]);
            if (value) return value - 1u;
            return freebsd_open(process, (uint32_t)-100, args[0], args[1], args[2]);
        case 6: return linux_close(process, (int)(int32_t)args[0]);
        case 54:
            if (bsd_is_foreground(args[1])) return bsd_foreground_ioctl(process, (int)(int32_t)args[0], args[1], args[2]);
            return freebsd_ioctl(process, (int)(int32_t)args[0], args[1], args[2]);
        case 92: return freebsd_fcntl(process, (int)(int32_t)args[0], args[1], args[2]);
        case 416: return freebsd_sigaction(process, args[0], args[1], args[2]);
        case 417: return arm ? freebsd_sigreturn_arm(process, args[0]) : process->is_64 ? freebsd_rt_sigreturn(process, args[0]) : freebsd_sigreturn32(process, args[0]);
        case 20: return process->pid;
        case 73: return linux_munmap(process, args[0], args[1]);
        case 74: return freebsd_mprotect(args[0], args[1], process->is_64);
        case 121: return bsd_write(process, (int)(int32_t)args[0], args[1], args[2], 1);
        case 197:
        case 477:
            offset = process->is_64 ? args[5] : (arm32 || number == 197) ? (args[7] << 32) | args[6] : (args[6] << 32) | args[5];
            return freebsd_mmap(process, args, offset);
        case 478:
        case 199:
            if (process->is_64) return linux_lseek(process, (int)(int32_t)args[0], (int64_t)args[1], args[2]);
            offset = (args[3] << 32) | args[2];
            value = linux_lseek(process, (int)(int32_t)args[0], (int64_t)offset, args[4]);
            if (!arm && value < (uint64_t)-(int64_t)4095) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(value >> 32);
            return value;
        case 97: /* socket, with SOCK_NONBLOCK, SOCK_CLOEXEC */
            value = linux_sys_socket(process, args[0], (args[1] & 0xffu) | (args[1] & UINT32_C(0x20000000) ? 0x800u : 0u), args[2]);
            if (value < LINUX_MAX_FDS) process->fd_cloexec[value] = (args[1] & UINT32_C(0x10000000)) != 0;
            return value;
        case 98: return linux_sys_connect(process, (int)(int32_t)args[0], args[1], args[2]);
        case 104: return linux_sys_bind(process, (int)(int32_t)args[0], args[1], args[2]);
        case 106: return linux_sys_listen(process, (int)(int32_t)args[0], args[1]);
        case 30:
            bsd_socket_begin(process);
            return bsd_socket_wait(process, (int)(int32_t)args[0], 0, linux_sys_accept(process, (int)(int32_t)args[0], args[1], args[2], 0));
        case 541:
            bsd_socket_begin(process);
            value = bsd_socket_wait(process, (int)(int32_t)args[0], 0, linux_sys_accept(process, (int)(int32_t)args[0], args[1], args[2], args[3] & UINT32_C(0x20000000) ? 0x800u : 0u));
            if (self->state != BSD_THREAD_WAITING && value < LINUX_MAX_FDS) process->fd_cloexec[value] = (args[3] & UINT32_C(0x10000000)) != 0;
            return value;
        case 29: case 133: case 134: return bsd_socket_transfer(process, number, args);
        case 32: return linux_sys_getsockname(process, (int)(int32_t)args[0], args[1], args[2], 0);
        case 31: return linux_sys_getsockname(process, (int)(int32_t)args[0], args[1], args[2], 1);
        case 105: return linux_sys_setsockopt(process, (int)(int32_t)args[0]);
        case 118: return linux_sys_getsockopt(process, (int)(int32_t)args[0], args[3], args[4]);
        default: return freebsd_extra(process, number, args);
    }
}

static uint64_t linux_dispatch_ppc(xxemul_linux_process *process, uint32_t number)
{
    switch (number) {
        case 1: case 234: return linux_dispatch_i386(process, 1); /* exit, exit_group */
        case 3: case 4: case 6: return linux_dispatch_i386(process, number); /* read, write, close */
        case 54: return linux_dispatch_i386(process, 54); /* ioctl */
        case 20: case 64: case 207: return 1000; /* getpid, getppid, gettid */
        case 24: case 47: case 49: case 50: return 0; /* uid/gid */
        case 146: return linux_writev(process, (int)linux_arg(process, 0), linux_arg(process, 1), linux_arg(process, 2));
        default: break;
    }
    if (process->emulator->arch != XXEMUL_ARCH_PPC) return linux_error(LINUX_ENOSYS); /* SPARC's numbers part here */
    switch (number) {
        case 5: case 19: case 45: case 85: case 91: case 125: case 140: case 174: case 192: /* files and memory: i386's numbers */
            return linux_dispatch_i386(process, number);
        case 90: return linux_mmap(process, linux_arg(process, 0), linux_arg(process, 1), linux_arg(process, 3), (int)(int32_t)linux_arg(process, 4), linux_arg(process, 5));
        case 232: return 1000; /* set_tid_address */
        default: return linux_error(LINUX_ENOSYS);
    }
}

/* A memory access failed. A FreeBSD program that handles SIGSEGV gets it
 * (Go turns a nil pointer into a panic that way). Returns 0 when it does not. */
int xxemul_linux_memory_fault(xxemul_linux_process *process)
{
    xxemul *e = process->emulator;
    if (!process->freebsd || process->exited || process->sigaction_table[11].handler <= 1u) return 0;
    freebsd_threads_begin(process);
    if (freebsd_self(process)->in_signal || (freebsd_self(process)->sigmask >> 10 & 1u)) return 0;
    freebsd_deliver(process, 11u, linux_current_pc(e), 1u /* SEGV_MAPERR */, e->fault_address_valid ? e->fault_address : 0u);
    e->dos_context_transfer = 0u; /* between instructions already */
    return 1;
}

int xxemul_linux_has_fpe_handler(xxemul_linux_process *process)
{
    /* The BSD frame supports synchronous exceptions with a restart address. */
    if (!process->freebsd || process->exited || process->sigaction_table[8].handler <= 1u) return 0;
    freebsd_threads_begin(process);
    return !freebsd_self(process)->in_signal && !(freebsd_self(process)->sigmask >> 7u & 1u);
}

void xxemul_linux_fpe(xxemul_linux_process *process, unsigned code)
{
    xxemul *e = process->emulator;
    freebsd_deliver(process, 8u, e->x86.ip, code, e->x86.ip);
}

int xxemul_linux_sse_fpe(xxemul_linux_process *process, unsigned code)
{
    /* Both of these frames can restore an updated MXCSR on sigreturn. */
    if ((!process->freebsd && !process->tux) || process->exited || process->sigaction_table[8].handler <= 1u) return 0;
    freebsd_threads_begin(process);
    if (freebsd_self(process)->in_signal || (freebsd_self(process)->sigmask >> 7u & 1u)) return 0;
    xxemul_linux_fpe(process, code);
    return process->emulator->dos_context_transfer != 0u;
}

xxemul_status xxemul_linux_dispatch(xxemul_linux_process *process)
{
    xxemul *emulator;
    uint32_t number;
    uint64_t result;
    if (process == NULL || process->emulator == NULL || process->exited) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator = process->emulator;
    if (emulator->arch == XXEMUL_ARCH_ARM) number = (uint32_t)emulator->arm.gpr[process->is_64 ? 8 : 7];
    else if (emulator->arch == XXEMUL_ARCH_PPC) number = (uint32_t)emulator->ppc.gpr[0];
    else if (emulator->arch == XXEMUL_ARCH_RISCV) number = (uint32_t)emulator->riscv.x[17];
    else if (emulator->arch == XXEMUL_ARCH_SPARC) number = (uint32_t)emulator->sparc.r[1];
    else if (emulator->arch == XXEMUL_ARCH_MIPS)
        number = process->is_64 ? (emulator->mips64.gpr[2] > UINT32_MAX ? UINT32_MAX : (uint32_t)emulator->mips64.gpr[2]) : emulator->mips.gpr[2];
    else number = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    if (process->syscall_stats_enabled) {
        uint32_t base = process->is_64 ? 5000u : 4000u;
        uint32_t slot = emulator->arch == XXEMUL_ARCH_MIPS && number >= base ? number - base : number;
        ++process->syscall_total;
        if (slot < sizeof(process->syscall_counts) / sizeof(process->syscall_counts[0])) ++process->syscall_counts[slot];
        if (process->first_syscall_count < sizeof(process->first_syscalls) / sizeof(process->first_syscalls[0]))
            process->first_syscalls[process->first_syscall_count++] = number;
    }
    /* The Thumb interpreter keeps ranges between runs. Drop them before
     * an ARM32 syscall, which can partially change mappings before failing. */
    if (process->fast_memory != NULL && emulator->arch == XXEMUL_ARCH_ARM && !process->is_64) {
        memset(process->fast_memory->mapping, 0, sizeof(process->fast_memory->mapping));
        process->fast_memory->next = 0u;
    }
    process->argument_fault = 0;
    process->legacy_stat = 0;
    process->console_blocked = 0;
    if (process->freebsd) {
        freebsd_threads_begin(process);
        ++process->bsd_calls;
    }
    if (process->netbsd) result = netbsd_dispatch(process, number);
    else if (process->openbsd) result = openbsd_dispatch(process, number);
    else if (process->tux) result = tux_dispatch(process, number);
    else if (process->freebsd) result = freebsd_dispatch(process, number);
    else if (emulator->arch == XXEMUL_ARCH_ARM) result = process->is_64 ? linux_dispatch_arm64(process, number) : linux_dispatch_arm32(process, number);
    else if (emulator->arch == XXEMUL_ARCH_PPC) result = linux_dispatch_ppc(process, number);
    else if (emulator->arch == XXEMUL_ARCH_RISCV) result = linux_dispatch_arm64(process, number); /* both use the generic table */
    else if (emulator->arch == XXEMUL_ARCH_SPARC) result = linux_dispatch_ppc(process, number == 188 ? 1 : number); /* The old numbers, as far as that table goes; exit_group is 188. */
    else if (emulator->arch == XXEMUL_ARCH_MIPS) result = process->is_64 ? linux_dispatch_mips64(process, number) : linux_dispatch_mips32(process, number);
    else result = process->is_64 ? linux_dispatch_amd64(process, number) : linux_dispatch_i386(process, number);
    if (process->console_blocked) { /* nothing has changed; the CPU stays at the call */
        if (process->freebsd) --process->bsd_calls;
        return XXEMUL_STATUS_INPUT_REQUIRED;
    }
    if (process->argument_fault) result = linux_error(LINUX_EFAULT);
    if (process->signal_return) process->signal_return = 0; /* rt_sigreturn set the registers itself */
    else if (!process->freebsd || !process->threads[process->thread_current].retry || process->threads[process->thread_current].state != BSD_THREAD_WAITING)
        linux_result(process, result);
    if (process->freebsd) process->threads[process->thread_current].retrying = 0; /* the call has been made again */
    if (process->freebsd && !process->exited) {
        if (process->family && process->threads[process->thread_current].state != BSD_THREAD_WAITING) ++process->family->changes;
        if (!freebsd_schedule(process)) {
            if (bsd_family_others(process) || BSD_AT_TERMINAL(process)) { /* one of them, or a key, may change something */
                process->parked = 1;
                return XXEMUL_STATUS_INPUT_REQUIRED;
            }
            /* Every thread waits for another one, for ever. */
            process->exited = 1;
            process->exit_code = 255;
            emulator->halted = 1;
        }
    }
    linux_signal_poll(process); /* deliver SIGIO if a serial fd just became readable */
    if (process->stopped && !process->exited) return bsd_park(process);
    return process->exited ? XXEMUL_STATUS_HALTED : XXEMUL_STATUS_OK;
}

void xxemul_linux_tick(xxemul_linux_process *process)
{
    uint32_t transfer;
    if (process->family == NULL || process->exited) return;
    if ((!process->bsd_alarm || process->bsd_alarm > freebsd_now(process)) && !bsd_signal_due(process)) return;
    bsd_alarm_check(process);
    if (process->exited) return;
    if (process->console_blocked) bsd_interrupt_read(process);
    transfer = process->emulator->dos_context_transfer;
    process->emulator->dos_context_transfer = 1u; /* the program goes on at IP itself: no call is being made */
    linux_signal_poll(process);
    process->emulator->dos_context_transfer = transfer != 0u;
}

#include "xxemul_linux_state.inc"
