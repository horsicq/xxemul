#include "guest_machine.h"

#include <xxemul/xxemul_cpm.h>

#include <stdio.h>
#include <string.h>

guest_machine *guest_open(const guest_options *options, guest_output output, void *context, char *error, size_t error_size)
{
    xxemul_cpm_config config = {0};
    if (options->format && strcmp(options->format, "8080") == 0) {
        config.cpu = XXEMUL_CPM_CPU_8080;
    } else if (options->format && strcmp(options->format, "z80") != 0 &&
               strcmp(options->format, "cpm") != 0 && strcmp(options->format, "com") != 0) {
        snprintf(error, error_size, "CP/M format must be cpm, com, z80 or 8080");
        return NULL;
    }
    config.program_path = options->path;
    config.working_directory = options->workdir;
    if (options->argc > 1) {
        config.argument_count = (size_t)options->argc - 1;
        config.arguments = options->argv + 1;
    }
    for (size_t slot = 1; slot < sizeof(config.mounts) / sizeof(config.mounts[0]); ++slot) config.mounts[slot] = options->mounts[slot];
#if defined(GUEST_MAX_IMAGE_MOUNTS)
    /* CP/M has a single drive A:; mount the first disk image there. */
    if (options->image_count > 0) {
        config.image_path = options->images[0].path;
        config.image_writable = options->images[0].writable;
    }
#endif
    return (guest_machine *)xxemul_cpm_create(&config, output, context, error, error_size);
}

xxemul *guest_cpu(guest_machine *machine)
{
    return xxemul_cpm_get_cpu((xxemul_cpm *)machine);
}

void guest_close(guest_machine *machine)
{
    xxemul_cpm_destroy((xxemul_cpm *)machine);
}

guest_result guest_run(guest_machine *machine, size_t instructions, uint64_t *executed)
{
    switch (xxemul_cpm_run((xxemul_cpm *)machine, instructions, executed)) {
    case XXEMUL_CPM_RUNNING: return GUEST_RUNNING;
    case XXEMUL_CPM_WAITING: return GUEST_WAITING;
    case XXEMUL_CPM_EXITED: return GUEST_EXITED;
    case XXEMUL_CPM_FAILED: return GUEST_FAILED;
    }
    return GUEST_FAILED;
}

int guest_exit_code(const guest_machine *machine)
{
    return xxemul_cpm_exit_code((const xxemul_cpm *)machine);
}

const char *guest_error(const guest_machine *machine)
{
    return xxemul_cpm_error((const xxemul_cpm *)machine);
}

int guest_key(guest_machine *machine, uint8_t ascii, uint8_t scan_code)
{
    (void)scan_code;
    return ascii && xxemul_cpm_push_key((xxemul_cpm *)machine, ascii);
}

xxemul_status guest_save_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    return xxemul_cpm_save_state((xxemul_cpm *)machine, path, error, error_size);
}

xxemul_status guest_load_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    return xxemul_cpm_load_state((xxemul_cpm *)machine, path, error, error_size);
}
