#ifndef CX_RETRO_AUDIO_H
#define CX_RETRO_AUDIO_H

#include <stddef.h>
#include <stdint.h>

typedef struct guest_machine guest_machine;
typedef struct retro_audio retro_audio;

retro_audio *retro_audio_create(void);
/* Live DOS playback advances the guest to maintain queued audio. */
/* PIT clocks of sound that the device can take now; UINT64_MAX without a device. */
uint64_t retro_audio_missing_clocks(retro_audio *audio);
int retro_audio_needs_work(const retro_audio *audio);
void retro_audio_pump(retro_audio *audio, guest_machine *guest, int guest_finished);
/* Preserve the submitted and generated samples while the guest is paused. */
void retro_audio_pause(retro_audio *audio, int paused);
/* Host playback level 0..100 and mute; scales submitted samples (not WAV capture). */
void retro_audio_set_volume(retro_audio *audio, int volume, int muted);
void retro_audio_drop(retro_audio *audio);
void retro_audio_destroy(retro_audio *audio);

#endif
