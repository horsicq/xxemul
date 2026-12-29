/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
#ifndef XXEMUL_ATARIST_H
#define XXEMUL_ATARIST_H

#include <xxemul/xxemul.h>
#include <xxemul/xxemul_devices.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Available with XXEMUL_ENABLE_ATARIST. XXEMUL_IMAGE_ATARI_PRG takes a GEMDOS
 * program, a floppy disk (.ST, .MSA) or a TOS ROM of an ST (192 or 256 KiB).
 * Programs and disks run on a built-in TOS unless a ROM is given. */
enum { XXEMUL_ATARI_UNKNOWN, XXEMUL_ATARI_PROGRAM, XXEMUL_ATARI_DISK, XXEMUL_ATARI_ROM };
XXEMUL_API int xxemul_atari_image_kind(const void *image, size_t size);

/* The first four bytes of the relocation stream are a big-endian offset into
 * the combined TEXT/DATA. */
XXEMUL_API int xxemul_atari_relocations_valid(uint32_t length, const void *stream, size_t size);

/* Before xxemul_start_process(). */
XXEMUL_API xxemul_status xxemul_atari_set_rom(xxemul *emulator, const void *image, size_t size);
XXEMUL_API xxemul_status xxemul_atari_set_monochrome(xxemul *emulator, int enabled);
/* A host folder as a drive (A-P) of the built-in TOS. */
XXEMUL_API xxemul_status xxemul_atari_mount(xxemul *emulator, char letter, const char *directory);
/* Drive 0 or 1; a NULL path takes the disk out. A writable .ST image is
 * written back when it is taken out. Also possible while the guest runs. */
XXEMUL_API xxemul_status xxemul_atari_insert_disk(xxemul *emulator, unsigned drive, const char *path, int writable);

/* Call between guest instructions. */
XXEMUL_API xxemul_status xxemul_atari_device_input(xxemul *emulator, const xxemul_input_event *event);
XXEMUL_API xxemul_status xxemul_atari_publish_video(xxemul *emulator, xxemul_devices *devices);
/* A processor of 1 to 8 times 8 MHz; the rest of the machine keeps its time. */
XXEMUL_API xxemul_status xxemul_atari_set_speed(xxemul *emulator, unsigned times);
/* Elapsed guest time in cycles of XXEMUL_ATARI_CLOCK_HZ. */
#define XXEMUL_ATARI_CLOCK_HZ 8021247u
XXEMUL_API uint64_t xxemul_atari_clock(const xxemul *emulator);

#ifdef __cplusplus
}
#endif
#endif
