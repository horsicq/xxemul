#ifndef XXEMUL_AUDIO_H
#define XXEMUL_AUDIO_H

#include <stdbool.h>
#include <xxemul/xxemul.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { XXEMUL_AUDIO_SAMPLE_RATE = 48000, XXEMUL_AUDIO_CHANNELS = 1 };
enum {
    XXEMUL_DOS_AUDIO_PIT_HZ = 1193182,
    XXEMUL_DOS_AUDIO_CLOCKS_PER_INSTRUCTION = 16,
    XXEMUL_DOS_AUDIO_HIGH_RATE_CLOCKS_PER_INSTRUCTION = 1
};

/* Set the nominal PIT clocks per instruction for an active DOS guest.
 * Valid values are 1 to 16, with a default of 16. A fast guest-programmed
 * IRQ0 divisor can reduce this quantum for both the timer and speaker. */
XXEMUL_API xxemul_status xxemul_dos_set_clock_quantum(xxemul *emulator, unsigned pit_clocks_per_instruction);

/* Limit the PIT clocks per instruction while the guest has its own divisor on
 * channel 0 (0 = no limit, the default). Such a program may measure the
 * processor with the timer: a Sound Blaster FM driver counts loops in 7000
 * clocks, and a count below an XT's rounds to 0, which its delay loops take
 * as 65536. A limit of 2 looks fast enough to it. */
XXEMUL_API xxemul_status xxemul_dos_set_programmed_clock_limit(xxemul *emulator, unsigned pit_clocks_per_instruction);

/* The speed of an active DOS guest in instructions per millisecond of its own
 * clock, for real and for protected mode (both 0 = the quanta above). Several
 * instructions can take one PIT clock then, and the video status port follows
 * the clock: a program that waits for the retrace gets 60 or 70 in a second. */
XXEMUL_API xxemul_status xxemul_dos_set_speed(xxemul *emulator, unsigned instructions_per_ms, unsigned protected_mode_instructions_per_ms);
/* PIT clocks (XXEMUL_DOS_AUDIO_PIT_HZ in a second) the guest has run, and about how many instructions some take now. */
XXEMUL_API uint64_t xxemul_dos_clock(const xxemul *emulator);
XXEMUL_API uint64_t xxemul_dos_instructions_in(const xxemul *emulator, uint64_t pit_clocks);

/* A session supplies signed, 16-bit mono PCM. The caller drains it from the
 * emulation thread. On overflow the queue retains the most recent frames.
 * Sessions start disabled (the null sink). */
XXEMUL_API xxemul_status xxemul_audio_enable(xxemul *emulator, bool enabled);
XXEMUL_API size_t xxemul_audio_read(xxemul *emulator, int16_t *samples, size_t frames);
XXEMUL_API void xxemul_audio_discard(xxemul *emulator);

/* Advance the DOS speaker while the session is running but the CPU awaits
 * input. Each quantum is one nominal DOS instruction period. Does not advance
 * BIOS IRQ0 or execute guest instructions. Other sessions ignore this call. */
XXEMUL_API void xxemul_audio_idle(xxemul *emulator, size_t instruction_quanta);

typedef struct xxemul_audio_wav xxemul_audio_wav;

/* The offline sink writes little-endian PCM and finalizes sizes when closed.
 * Close the sink after write errors as well as successful runs. */
XXEMUL_API xxemul_audio_wav *xxemul_audio_wav_open(const char *path, xxemul_status *status);
XXEMUL_API xxemul_status xxemul_audio_wav_write(xxemul_audio_wav *wav, const int16_t *samples, size_t frames);
XXEMUL_API xxemul_status xxemul_audio_wav_close(xxemul_audio_wav *wav);

#ifdef __cplusplus
}
#endif
#endif
