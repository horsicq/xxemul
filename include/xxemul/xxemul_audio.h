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

/* Set the PIT clocks advanced per instruction for an active DOS guest.
 * Valid values are 1 to 16, with a default of 16. Use a smaller quantum
 * for a high-rate timer interrupt, and pace live playback to the same quantum. */
XXEMUL_API xxemul_status xxemul_dos_set_clock_quantum(xxemul *emulator, unsigned pit_clocks_per_instruction);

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
