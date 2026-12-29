/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_LINUX_H
#define XXEMUL_LINUX_H

#include "xxemul/xxemul.h"

#include <stddef.h>
#include <stdint.h>

typedef struct xxemul_linux_process xxemul_linux_process;
typedef void (*xxemul_linux_output_callback)(void *context, int descriptor, const void *bytes, size_t size);

/* Shared bounded ELF process services. OSABI0/3 (and ARM32 OSABI97) select
 * Linux; FreeBSD OSABI9 (static ET_EXEC or self-contained PIE) uses i386 stack or amd64/ARM register arguments.
 * Unknown/legacy FreeBSD branding and unsupported FreeBSD architectures fail.
 * The caller owns the emulator. argv includes argv[0]; when empty, the
 * executable path is used. The working directory confines host file I/O. */
xxemul_linux_process *xxemul_linux_create(xxemul *emulator, const char *executable_path, const char *working_directory, int argc, const char *const *argv);
/* Start a replacement ELF already held in guest memory (such as a memfd).
 * The image and argument strings are copied; the caller retains ownership. */
xxemul_linux_process *xxemul_linux_create_image(xxemul *emulator, const uint8_t *image, size_t image_size, const char *guest_executable_path,
                                                const char *working_directory, int argc, const char *const *argv, int envc, const char *const *envp);
void xxemul_linux_destroy(xxemul_linux_process *process);
void xxemul_linux_set_output(xxemul_linux_process *process, xxemul_linux_output_callback callback, void *context);

/* Called for int 0x80 (i386 Linux/FreeBSD), syscall (amd64 Linux/FreeBSD or MIPS o32 Linux),
 * or svc #0 (Linux ARM EABI/AArch64), after instruction decode.
 * The CPU still owns advancement of IP and the final HALTED step result. */
xxemul_status xxemul_linux_dispatch(xxemul_linux_process *process);
/* Between instructions: a NetBSD or OpenBSD program that makes no calls gets its SIGALRM. */
void xxemul_linux_tick(xxemul_linux_process *process);
/* NetBSD, OpenBSD: is it the first process of such a program? Then xxemul_run() runs all of them (xxemul_bsd_processes.inc). */
int xxemul_linux_in_family(const xxemul_linux_process *process);
int xxemul_linux_job_control(const xxemul_linux_process *process);
xxemul_status xxemul_linux_run_family(xxemul *machine, uint64_t limit, uint64_t *executed);
int xxemul_linux_memory_fault(xxemul_linux_process *process);
int xxemul_linux_has_fpe_handler(xxemul_linux_process *process);
void xxemul_linux_fpe(xxemul_linux_process *process, unsigned code);
int xxemul_linux_sse_fpe(xxemul_linux_process *process, unsigned code);
int xxemul_elf_freebsd_dynamic(const uint8_t *image, size_t size); /* xxemul_elf.c */
int xxemul_elf_linux_linker(const uint8_t *image, size_t size);    /* the same */
int xxemul_linux_has_exited(const xxemul_linux_process *process);
int xxemul_linux_exit_code(const xxemul_linux_process *process);

/* A self-unpacking ELF may execve an in-memory image. The returned bytes are
 * borrowed until the process is destroyed; the caller creates the successor. */
const uint8_t *xxemul_linux_exec_image(const xxemul_linux_process *process, size_t *size);
/* Give an execve successor the folders mounted in the previous process. */
int xxemul_linux_copy_mounts(xxemul_linux_process *process, const xxemul_linux_process *previous);
const char *xxemul_linux_working_directory(const xxemul_linux_process *process);
/* The pathname is exactly the guest argument; it is empty for
 * execveat(fd, "", ..., AT_EMPTY_PATH). dirfd/flags preserve that target. */
const char *xxemul_linux_exec_path(const xxemul_linux_process *process);
int xxemul_linux_exec_is_at(const xxemul_linux_process *process);
int xxemul_linux_exec_dirfd(const xxemul_linux_process *process);
uint64_t xxemul_linux_exec_flags(const xxemul_linux_process *process);
size_t xxemul_linux_exec_argc(const xxemul_linux_process *process);
const char *xxemul_linux_exec_argument(const xxemul_linux_process *process, size_t index);
size_t xxemul_linux_exec_envc(const xxemul_linux_process *process);
const char *xxemul_linux_exec_environment(const xxemul_linux_process *process, size_t index);

/* Call these before the original flat-region memory access. A return value
 * of 0 means the address is not in a Linux mmap; 1 means success; -1 means
 * a partial/invalid mapping. MAP_FIXED can intentionally cover the image. */
/* Host addresses of guest memory that the fast paths have looked up. */
#define XXEMUL_LINUX_FAST_MAPPINGS 16u
#define XXEMUL_LINUX_FAST_PAGES 256u
typedef struct xxemul_linux_fast_mapping {
    uint64_t low, high;
    uint8_t *data; /* of low */
    int writable;
} xxemul_linux_fast_mapping;
typedef struct xxemul_linux_fast_page {
    uint64_t tag; /* guest address, 1 for none */
    uint8_t *data;
    int writable;
} xxemul_linux_fast_page;
typedef struct xxemul_linux_fast_memory {
    xxemul_linux_fast_mapping mapping[XXEMUL_LINUX_FAST_MAPPINGS];
    unsigned next;
    xxemul_linux_fast_page page[XXEMUL_LINUX_FAST_PAGES];
} xxemul_linux_fast_memory;
/* Emptied whenever a mapping appears or goes; NULL without memory for it. */
xxemul_linux_fast_memory *xxemul_linux_fast_memory_get(xxemul_linux_process *process);
int xxemul_linux_fast_range(xxemul_linux_process *process, uint64_t address, uint64_t *low, uint64_t *high, uint8_t **data, int *writable);
int xxemul_linux_mapping_read(xxemul_linux_process *process, uint64_t address, void *buffer, size_t size);
int xxemul_linux_mapping_write(xxemul_linux_process *process, uint64_t address, const void *buffer, size_t size);

/* The x86 effective-address path adds this for FS/GS references. */
uint64_t xxemul_linux_segment_base(const xxemul_linux_process *process, unsigned segment_index, uint16_t selector);

#endif
