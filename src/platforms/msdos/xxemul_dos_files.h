/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_DOS_FILES_H
#define XXEMUL_DOS_FILES_H

#include "xxemul/xxemul.h"

#include <stddef.h>
#include <stdint.h>

/* Call after creating a DOS image and before stepping it. argv excludes argv[0].
 * C: is rooted at workdir, or at the program's directory if workdir is empty.
 * A failed start preserves the current session. Destroying the emulator stops it. */
xxemul_status xxemul_dos_files_start(xxemul *emulator, const char *workdir, const char *program_path, size_t argc, const char *const *argv);
xxemul_status xxemul_dos_files_mount(xxemul *emulator, char drive, const char *host_directory);
/* Mount a FAT12/16/32 disk image as `drive` (A..Z) with file-level access. */
xxemul_status xxemul_dos_files_mount_image(xxemul *emulator, char drive, const char *image_path, int writable);
uint16_t xxemul_dos_files_truename(xxemul *emulator, const char *guest, char *result, size_t capacity, size_t *result_size);
xxemul_status xxemul_dos_set_guest_environment(xxemul *emulator, const char *name, const char *value);
void xxemul_dos_files_stop(xxemul *emulator);
/* Initialize the two unopened PSP FCBs from offsets into its command tail. */
void xxemul_dos_init_default_fcbs(xxemul *emulator, const uint16_t tail_offsets[2]);

/* Internal INT 21h handle-service entry point. */
xxemul_status xxemul_dos_files_interrupt(xxemul *emulator, uint8_t function);
int xxemul_dos_files_standard(xxemul *emulator, uint16_t handle);
/* Echo a character-device write (DS:DX, CX long) to stdout when the matching
 * --serial (serial_device != 0) / --printer echo flag is set; else a no-op. */
void xxemul_dos_echo_device_write(xxemul *emulator, int serial_device);
void xxemul_dos_files_note_call(xxemul *emulator);
int xxemul_dos_files_end_psp(xxemul *emulator, uint8_t code, xxemul_status *status);
/* AH=0Ah line input: retain a partial line when the CPU retries the interrupt
 * after XXEMUL_STATUS_INPUT_REQUIRED. A CR completes the bounded guest buffer. */
xxemul_status xxemul_dos_buffered_input(xxemul *emulator);
/* AH=0Ch flushes before its first input attempt, retaining that fact while
 * the same interrupt waits so newly supplied keys survive a CPU retry. */
xxemul_status xxemul_dos_flush_input_begin(xxemul *emulator, uint8_t function);
void xxemul_dos_flush_input_end(xxemul *emulator, xxemul_status status);
void xxemul_dos_files_initialize_kernel(xxemul *emulator);
int xxemul_dos_files_list_of_lists(xxemul *emulator, uint16_t *segment, uint16_t *offset);

/* Memory allocation strategy belongs to the DOS process session.
 * The default before process startup is first-fit (0). */
uint16_t xxemul_dos_files_allocation_strategy(xxemul *emulator);
int xxemul_dos_files_set_allocation_strategy(xxemul *emulator, uint16_t strategy);

/* Returns 4 KiB cluster counts. DOS drive numbers are one-based; 0 is default. */
int xxemul_dos_files_drive_space(xxemul *emulator, uint8_t drive, uint16_t *available, uint16_t *total);

/* Same-emulator real-mode EXEC/termination. A successful transfer is consumed
 * by the x86 instruction step, so debugger hooks observe every child step. */
xxemul_status xxemul_dos_files_exec(xxemul *emulator);
int xxemul_dos_files_return_to_parent(xxemul *emulator, uint8_t code, xxemul_status *status);
int xxemul_dos_files_return_resident(xxemul *emulator, uint8_t code, uint16_t paragraphs, xxemul_status *status);
uint16_t xxemul_dos_files_child_status(xxemul *emulator);
uint16_t xxemul_dos_files_mcb_head(const xxemul *emulator);
int xxemul_dos_suspend_dpmi(xxemul *emulator);
int xxemul_dos_files_child_active(xxemul *emulator);

#endif
