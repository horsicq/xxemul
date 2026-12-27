/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_XXEMUL_ELF_H
#define XXEMUL_XXEMUL_ELF_H

#include "xxemul.h"

#ifdef __cplusplus
extern "C" {
#endif

/** File images in the active ELF guest. Main program first. End is
 * exclusive. Paths are borrowed for the duration of the callback. */
typedef void (*xxemul_elf_image_fn)(void *user, const char *path, uint64_t base, uint64_t end, uint64_t code);
XXEMUL_API int xxemul_elf_visit_images(const xxemul *cpu, xxemul_elf_image_fn visit, void *user);

typedef struct xxemul_elf_shared xxemul_elf_shared;

typedef struct xxemul_elf_shared_info {
    uint64_t load_bias;
    uint64_t image_address;
    size_t image_size;
    uint64_t auxiliary_address;
    size_t auxiliary_size;
    uint64_t stack_address;
    size_t stack_size;
    xxemul_arch arch;
    xxemul_mode mode;
    uint16_t machine;
} xxemul_elf_shared_info;

/** Resolve an undefined ELF symbol to an explicit guest address. The CPU and
 * auxiliary arena are available for writing guest thunks/data. A successful
 * zero address is permitted only for weak symbols. Version is NULL for an
 * unversioned import, otherwise its exact ELF version name. No host code runs. */
typedef xxemul_status (*xxemul_elf_import_resolver)(void *context, xxemul *emulator, const xxemul_elf_shared_info *info, const char *name, const char *version,
                                                    int is_weak, uint64_t *address);

typedef struct xxemul_elf_shared_config {
    /** Zero selects 0x10000000. Added to ELF virtual addresses. */
    uint64_t load_bias;
    /** Zero selects 64 MiB, including mapped memory and loader metadata. */
    size_t max_memory_bytes;
    /** Zero selects 1 MiB each. Both arenas are rounded to pages. */
    size_t stack_bytes;
    size_t auxiliary_bytes;
    /** Zero selects 65536 symbols and 1048576 relocations. */
    uint32_t max_symbols;
    uint32_t max_relocations;
    xxemul_elf_import_resolver import_resolver;
    void *import_context;
} xxemul_elf_shared_config;

typedef struct xxemul_elf_result {
    xxemul_status status;
    uint32_t relocations;
    uint32_t imports;
    char diagnostic[256];
} xxemul_elf_result;

/** Loads supported ET_DYN PT_LOAD segments and BSS, applies supported
 * REL/RELA relocations, and owns its CPU. The input need not outlive this call.
 * MIPS32 o32 and MIPS64 n64 support both byte orders and bounded primary-GOT
 * relocations. Other supported machines use little-endian ELF.
 * Dependencies are supplied through the import resolver, never auto-loaded.
 * TLS, used IFUNC symbols, packed relocations and unknown relocation types
 * fail explicitly. Constructors are only
 * inventoried: the caller must execute them with the guest ABI and a budget. */
XXEMUL_API xxemul_elf_shared *xxemul_elf_shared_create(const void *image, size_t image_size, const xxemul_elf_shared_config *config, xxemul_elf_result *result);
XXEMUL_API void xxemul_elf_shared_destroy(xxemul_elf_shared *module);
/** Borrowed CPU/info; both remain valid until module destruction. */
XXEMUL_API xxemul *xxemul_elf_shared_emulator(xxemul_elf_shared *module);
XXEMUL_API const xxemul_elf_shared_info *xxemul_elf_shared_get_info(const xxemul_elf_shared *module);
/** Looks up a defined visible global/weak dynamic symbol; missing names return
 * ADDRESS_FAULT. Clears address on failure. ARM function addresses retain the
 * Thumb bit. Does not execute the symbol. */
XXEMUL_API xxemul_status xxemul_elf_shared_find_export(const xxemul_elf_shared *module, const char *name, uint64_t *address);
/** DT_INIT precedes the relocated DT_INIT_ARRAY, excluding null/-1 entries.
 * Initializer addresses must belong to an executable PT_LOAD segment. */
XXEMUL_API size_t xxemul_elf_shared_initializer_count(const xxemul_elf_shared *module);
XXEMUL_API xxemul_status xxemul_elf_shared_initializer_at(const xxemul_elf_shared *module, size_t index, uint64_t *address);

/** Ordinary ELF image loading also admits bounded i386/amd64/ARM/AArch64/MIPS/RISC-V
 * ET_DYN libraries: no PT_INTERP, DF_1_PIE or DT_NEEDED. A self-named library
 * may also alias its DT_INIT in e_entry (as library packers do). Startup runs
 * DT_INIT before reading the live DT_INIT_ARRAY, with guest SysV or AAPCS
 * arguments. ARM callbacks select ARM/Thumb state from their address tag;
 * ARM/AArch64 use LR and an aligned SP for each initializer.
 * MIPS o32 uses a0-a2, t9, ra and an aligned SP with argument home space;
 * MIPS n64 uses 64-bit argument/PIC registers and a sixteen-byte aligned SP;
 * returns are consumed only after their delay slot has executed.
 * RV32 and RV64 use a0-a2, ra and a sixteen-byte aligned SP.
 * Completion halts with load-result zero and retains initialized exports.
 * The borrowed info is NULL for ordinary executable/non-ELF images. */
XXEMUL_API const xxemul_elf_shared_info *xxemul_elf_primary_get_info(const xxemul *emulator);
/* A shared library can yield to the emulator between initializers. */
XXEMUL_API int xxemul_elf_primary_is_dispatch(const xxemul *emulator, uint64_t address);
XXEMUL_API xxemul_status xxemul_elf_primary_find_export(const xxemul *emulator, const char *name, uint64_t *address);
/** Look up a static executable symbol or a dynamic export in the image
 * or a linked guest library.
 * With offset, also resolve addresses within the declared extent of a
 * function or data object. The name is borrowed until destruction. NULL means no match. */
XXEMUL_API const char *xxemul_elf_symbol_at(const xxemul *emulator, uint64_t address, uint64_t *offset);
/** As above, also returning the borrowed DT_NEEDED name for linked
 * library symbols, or NULL for a primary image or no match. */
XXEMUL_API const char *xxemul_elf_lookup_symbol(const xxemul *emulator, uint64_t address, uint64_t *offset, const char **dependency);
/** Format library!symbol+offset where available. The result is either
 * buffer, a borrowed name if formatting is unnecessary or does not fit,
 * or NULL when the address has no associated symbol. */
XXEMUL_API const char *xxemul_elf_describe_symbol(const xxemul *emulator, uint64_t address, char *buffer, size_t capacity);
/** Enumerate visible, executable STT_FUNC exports in a primary library.
 * Set cursor to zero before the first call. The name is borrowed until
 * destruction. A NULL result ends enumeration. No guest code runs. */
XXEMUL_API const char *xxemul_elf_primary_next_function(const xxemul *emulator, size_t *cursor, uint64_t *address);
/** Schedule one function after the library constructors, before starting
 * the process. Uses the same argc, argv, envp convention as the constructors.
 * The caller must select a compatible function. Returns its tagged address. */
XXEMUL_API xxemul_status xxemul_elf_primary_select_function(xxemul *emulator, const char *name, uint64_t *address);

/** Consume argv[1] = --export=NAME only for a primary shared library.
 * On selection, argv points to the supplied storage (capacity in pointers,
 * including the trailing NULL), and selected receives the tagged address.
 * Otherwise argv and argc are unchanged and selected is zero. */
XXEMUL_API xxemul_status xxemul_elf_primary_launch_args(xxemul *emulator, int *argc, const char *const **argv,
                                              const char **storage, size_t capacity, uint64_t *selected);

/** Nonzero while the loader still has to call the selected export.
 * Its address may also be used by a constructor before that call. */
XXEMUL_API int xxemul_elf_primary_function_pending(const xxemul *emulator);

/** Analysis entry is the first actual initializer, retaining its ARM Thumb
 * state tag; the original ELF e_entry
 * is preserved. Returns OK plus zero for a library without initializers,
 * and UNSUPPORTED_IMAGE for an image which is not a primary library. */
XXEMUL_API xxemul_status xxemul_elf_primary_get_entry(const xxemul *emulator, uint64_t *address);

/** Run cursor of the primary-library loader, for a machine save-state: the
 * startup stage, the initializer-array position, the saved process vector, the
 * selected function and the loader diagnostic. Everything derived from the
 * image (segments, symbols, strings, initializers) is not part of it: a cursor
 * is only loaded into a machine created from the same image, which the
 * identity words stored with it verify.
 * save returns the bytes written (XXEMUL_ELF_PRIMARY_CURSOR_SIZE), or zero for
 * a machine without a primary library or a too small buffer. check validates a
 * cursor against the live loader and changes nothing; an empty cursor fits only
 * a machine without a primary library. load checks, then applies. */
#define XXEMUL_ELF_PRIMARY_CURSOR_SIZE 368u
XXEMUL_API size_t xxemul_elf_primary_save_cursor(const xxemul *emulator, void *buffer, size_t capacity);
XXEMUL_API xxemul_status xxemul_elf_primary_check_cursor(const xxemul *emulator, const void *buffer, size_t size);
XXEMUL_API xxemul_status xxemul_elf_primary_load_cursor(xxemul *emulator, const void *buffer, size_t size);

/** Whether an ELF program is made for NetBSD: 0 no, 1 yes and it needs the
 * dynamic linker of the system, 2 yes and it is static. The start of the file
 * (its headers and notes) is enough. */
XXEMUL_API int xxemul_elf_netbsd(const uint8_t *image, size_t size);
/** The same for OpenBSD, whose linker is /usr/libexec/ld.so. */
XXEMUL_API int xxemul_elf_openbsd(const uint8_t *image, size_t size);
/* A Linux program for x86, x86-64, ARM or ARM64 that names a dynamic linker: 1,
 * and its path goes to `name`. */
XXEMUL_API int xxemul_elf_linux_dynamic(const uint8_t *image, size_t size, char *name, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
