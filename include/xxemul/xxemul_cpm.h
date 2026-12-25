#ifndef XXEMUL_CPM_H
#define XXEMUL_CPM_H

#include <xxemul/xxemul.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Requires the optional xxemul::cpm component. */
typedef struct xxemul_cpm xxemul_cpm;

typedef enum xxemul_cpm_cpu {
    XXEMUL_CPM_CPU_Z80 = 0,
    XXEMUL_CPM_CPU_8080 = 1
} xxemul_cpm_cpu;

typedef enum xxemul_cpm_result {
    XXEMUL_CPM_RUNNING = 0,
    XXEMUL_CPM_WAITING,
    XXEMUL_CPM_EXITED,
    XXEMUL_CPM_FAILED
} xxemul_cpm_result;

typedef struct xxemul_cpm_config {
    const char *program_path;       /* UTF-8 path to a CP/M .COM program. */
    const char *working_directory; /* UTF-8 host directory mounted as A:, defaults to the current directory. */
    xxemul_cpm_cpu cpu;
    size_t argument_count;
    const char *const *arguments; /* Guest arguments, excluding the program name. */
    const char *image_path;       /* Optional FAT12/16/32 disk image served as drive A: (file-level). */
    int image_writable;           /* Nonzero to mount the image read/write. */
    const char *mounts[16];       /* Optional UTF-8 host folders for drives B: (1) through P: (15). */
} xxemul_cpm_config;

/* The callback receives console bytes on stream 1 during xxemul_cpm_run.
 * It must not reenter the emulator. On failure, returns NULL and writes a
 * diagnostic if error and error_size are supplied. */
xxemul_cpm *xxemul_cpm_create(const xxemul_cpm_config *config, xxemul_output_callback output, void *context, char *error, size_t error_size);
void xxemul_cpm_destroy(xxemul_cpm *emulator);

/* Run at most instruction_limit instructions and service calls. A zero limit
 * performs no work. When waiting for input, enqueue bytes and call again. */
xxemul_cpm_result xxemul_cpm_run(xxemul_cpm *emulator, uint64_t instruction_limit, uint64_t *executed);
/* Returns nonzero when the byte was queued. */
int xxemul_cpm_push_key(xxemul_cpm *emulator, uint8_t byte);
/* The diagnostic is owned by the emulator and may change on the next run. */
const char *xxemul_cpm_error(const xxemul_cpm *emulator);
int xxemul_cpm_exit_code(const xxemul_cpm *emulator);
/* Borrowed Z80/8080 core for debugger reads, disassembly and tracing between
 * xxemul_cpm_run calls; valid until xxemul_cpm_destroy. Execute the guest only
 * through xxemul_cpm_run, which also services BDOS and BIOS entry points.
 * NULL for a NULL emulator. */
xxemul *xxemul_cpm_get_cpu(xxemul_cpm *emulator);
/* Machine save-state (see xxemul_save_state): the CPU core and memory plus the
 * BDOS state (DMA, user, pending keys, directory search). Load into a machine
 * created for the same CPU; the drive A: directory or image of the live machine
 * is kept. Call between xxemul_cpm_run calls. error is optional. */
xxemul_status xxemul_cpm_save_state(xxemul_cpm *emulator, const char *path, char *error, size_t error_size);
xxemul_status xxemul_cpm_load_state(xxemul_cpm *emulator, const char *path, char *error, size_t error_size);

#ifdef __cplusplus
}
#endif

#endif
