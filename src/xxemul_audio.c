#include "xxemul_internal.h"

#include <string.h>
#include <xxemul/xxemul_audio.h>
#include <xxfclib/io/xx_io.h>
#include <xxfclib/memory/xx_memory.h>

enum {
    AUDIO_CAPACITY = 8192,
    PIT_HZ = XXEMUL_DOS_AUDIO_PIT_HZ,
    PIT_CLOCKS_PER_INSTRUCTION = XXEMUL_DOS_AUDIO_CLOCKS_PER_INSTRUCTION,
    SPEAKER_LEVEL = 8192
};

struct xxemul_audio_state {
    int16_t frames[AUDIO_CAPACITY];
    size_t read_position;
    size_t length;
    uint32_t sample_fraction;
};

struct xxemul_audio_wav {
    xx_io_device *file;
    uint32_t bytes;
    bool failed;
};

xxemul_status xxemul_audio_enable(xxemul *emulator, bool enabled)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!enabled) {
        xx_mem_free(emulator->audio);
        emulator->audio = NULL;
    } else if (!emulator->audio) {
        emulator->audio = xx_mem_calloc(1, sizeof(*emulator->audio));
        if (!emulator->audio) return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    return XXEMUL_STATUS_OK;
}

size_t xxemul_audio_read(xxemul *emulator, int16_t *samples, size_t frames)
{
    if (!emulator || !emulator->audio || !samples || emulator->in_step) return 0;
    xxemul_audio_state *audio = emulator->audio;
    if (frames > audio->length) frames = audio->length;
    size_t contiguous = AUDIO_CAPACITY - audio->read_position;
    if (contiguous > frames) contiguous = frames;
    memcpy(samples, audio->frames + audio->read_position, contiguous * sizeof(*samples));
    memcpy(samples + contiguous, audio->frames, (frames - contiguous) * sizeof(*samples));
    audio->read_position = (audio->read_position + frames) % AUDIO_CAPACITY;
    audio->length -= frames;
    return frames;
}

void xxemul_audio_discard(xxemul *emulator)
{
    if (emulator && emulator->audio && !emulator->in_step) emulator->audio->length = 0;
}

static void push_sample(xxemul_audio_state *audio, int16_t sample)
{
    audio->frames[(audio->read_position + audio->length) % AUDIO_CAPACITY] = sample;
    if (audio->length == AUDIO_CAPACITY) audio->read_position = (audio->read_position + 1u) % AUDIO_CAPACITY;
    else ++audio->length;
}

static bool speaker_high(const xxemul_pc_speaker *speaker, uint32_t phase)
{
    if (!speaker->reload || !(speaker->flags & 1u)) return true;
    if (speaker->mode == 2u) return phase != speaker->reload - 1u;
    return phase < (speaker->reload + 1u) / 2u;
}

static void advance_speaker(xxemul *emulator, uint64_t clocks)
{
    xxemul_pc_speaker *speaker = &emulator->pc_speaker;
    xxemul_audio_state *audio = emulator->audio;
    uint32_t start = speaker->phase;
    bool clock_speaker = speaker->reload != 0 && (speaker->flags & 1u) != 0;
    if (clock_speaker) speaker->phase = (uint32_t)((start + clocks) % speaker->reload);
    if (!audio) return;

    uint64_t scaled = clocks * XXEMUL_AUDIO_SAMPLE_RATE + audio->sample_fraction;
    uint64_t frames = scaled / PIT_HZ;
    /* Offline capture normally drains each instruction batch. A long idle
     * period can skip obsolete samples without losing oscillator phase. */
    uint64_t first = frames > AUDIO_CAPACITY ? frames - AUDIO_CAPACITY + 1u : 1u;
    for (uint64_t frame = first; frame <= frames; ++frame) {
        int16_t sample = 0;
        if (clock_speaker && (speaker->flags & 2u)) {
            uint64_t offset = (frame * PIT_HZ - audio->sample_fraction + XXEMUL_AUDIO_SAMPLE_RATE - 1u) / XXEMUL_AUDIO_SAMPLE_RATE;
            uint32_t phase = (uint32_t)((start + offset) % speaker->reload);
            sample = speaker_high(speaker, phase) ? SPEAKER_LEVEL : -SPEAKER_LEVEL;
        }
        push_sample(audio, sample);
    }
    audio->sample_fraction = (uint32_t)(scaled % PIT_HZ);
}

void xxemul_dos_audio_step(xxemul *emulator)
{
    advance_speaker(emulator, PIT_CLOCKS_PER_INSTRUCTION);
}

void xxemul_audio_idle(xxemul *emulator, size_t instruction_quanta)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step) return;
    /* Keep intermediate arithmetic in range even with adversarial callers. */
    const uint64_t max_quanta = (UINT64_MAX / XXEMUL_AUDIO_SAMPLE_RATE - PIT_HZ) / PIT_CLOCKS_PER_INSTRUCTION;
    if (instruction_quanta > max_quanta) instruction_quanta = (size_t)max_quanta;
    advance_speaker(emulator, (uint64_t)instruction_quanta * PIT_CLOCKS_PER_INSTRUCTION);
}

int xxemul_dos_speaker_in(xxemul *emulator, uint16_t port, uint8_t *value)
{
    xxemul_pc_speaker *speaker = &emulator->pc_speaker;
    if (port == 0x61u) {
        *value = (uint8_t)(speaker->flags | (speaker_high(speaker, speaker->phase) ? 0x20u : 0u));
        return 1;
    }
    if (port != 0x42u || !speaker->reload) return 0;
    uint16_t count = speaker->latch_valid ? speaker->latch : (uint16_t)(speaker->reload - speaker->phase);
    *value = (uint8_t)((speaker->access == 2u || speaker->read_high) ? count >> 8u : count);
    if (speaker->access == 3u && !speaker->read_high) speaker->read_high = 1;
    else speaker->read_high = speaker->latch_valid = 0;
    return 1;
}

void xxemul_dos_speaker_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    xxemul_pc_speaker *speaker = &emulator->pc_speaker;
    if (port == 0x61u) {
        if (!(speaker->flags & 1u) && (value & 1u)) speaker->phase = 0;
        speaker->flags = (uint8_t)(value & 0x0fu);
        return;
    }
    if (port == 0x43u && (value & 0xc0u) == 0x80u) {
        uint8_t access = (uint8_t)((value >> 4u) & 3u);
        if (!access) {
            if (!speaker->latch_valid && speaker->reload) {
                speaker->latch = (uint16_t)(speaker->reload - speaker->phase);
                speaker->latch_valid = 1;
                speaker->read_high = 0;
            }
            return;
        }
        uint8_t mode = (uint8_t)((value >> 1u) & 7u);
        if (mode >= 6u) mode = (uint8_t)(mode - 4u);
        speaker->mode = mode;
        speaker->access = (mode == 2u || mode == 3u) && !(value & 1u) ? access : 0u;
        speaker->phase = speaker->reload = 0;
        speaker->latch_valid = speaker->read_high = speaker->write_high = 0;
        return;
    }
    if (port != 0x42u || !speaker->access) return;
    if (speaker->access == 3u && !speaker->write_high) {
        speaker->write_low = value;
        speaker->write_high = 1;
        return;
    }
    uint32_t count = speaker->access == 1u ? value : (uint32_t)value << 8u;
    if (speaker->access == 3u) count |= speaker->write_low;
    speaker->reload = count ? count : UINT32_C(65536);
    speaker->phase = 0;
    speaker->write_high = 0;
}

static void le16(unsigned char *bytes, uint16_t value)
{
    bytes[0] = (unsigned char)value;
    bytes[1] = (unsigned char)(value >> 8u);
}

static void le32(unsigned char *bytes, uint32_t value)
{
    le16(bytes, (uint16_t)value);
    le16(bytes + 2, (uint16_t)(value >> 16u));
}

static bool write_header(const xxemul_audio_wav *wav)
{
    unsigned char header[44] = {0};
    memcpy(header, "RIFF", 4);
    le32(header + 4, wav->bytes + 36u);
    memcpy(header + 8, "WAVEfmt ", 8);
    le32(header + 16, 16);
    le16(header + 20, 1);
    le16(header + 22, XXEMUL_AUDIO_CHANNELS);
    le32(header + 24, XXEMUL_AUDIO_SAMPLE_RATE);
    le32(header + 28, XXEMUL_AUDIO_SAMPLE_RATE * XXEMUL_AUDIO_CHANNELS * 2u);
    le16(header + 32, XXEMUL_AUDIO_CHANNELS * 2u);
    le16(header + 34, 16);
    memcpy(header + 36, "data", 4);
    le32(header + 40, wav->bytes);
    return xx_io_seek64(wav->file, 0, SEEK_SET) == 0 && xx_io_write(wav->file, header, sizeof(header)) == (ssize_t)sizeof(header);
}

xxemul_audio_wav *xxemul_audio_wav_open(const char *path, xxemul_status *status)
{
    if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!path || !*path) return NULL;
    xxemul_audio_wav *wav = xx_mem_calloc(1, sizeof(*wav));
    if (!wav) {
        if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    wav->file = xx_io_file_open(path, "wb");
    if (!wav->file || !write_header(wav)) {
        if (wav->file) xx_io_close(wav->file);
        xx_mem_free(wav);
        if (status) *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    if (status) *status = XXEMUL_STATUS_OK;
    return wav;
}

xxemul_status xxemul_audio_wav_write(xxemul_audio_wav *wav, const int16_t *samples, size_t frames)
{
    unsigned char bytes[4096];
    if (!wav || (frames && !samples)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (wav->failed) return XXEMUL_STATUS_IO_ERROR;
    if (frames > (UINT32_MAX - 36u - wav->bytes) / 2u) return XXEMUL_STATUS_LIMIT_REACHED;
    while (frames) {
        size_t count = sizeof(bytes) / 2u;
        if (count > frames) count = frames;
        for (size_t i = 0; i < count; ++i) le16(bytes + i * 2u, (uint16_t)samples[i]);
        if (xx_io_write(wav->file, bytes, count * 2u) != (ssize_t)(count * 2u)) {
            wav->failed = true;
            return XXEMUL_STATUS_IO_ERROR;
        }
        wav->bytes += (uint32_t)(count * 2u);
        samples += count;
        frames -= count;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_audio_wav_close(xxemul_audio_wav *wav)
{
    if (!wav) return XXEMUL_STATUS_INVALID_ARGUMENT;
    bool ok = write_header(wav);
    if (xx_io_close(wav->file) != 0 || wav->failed) ok = false;
    xx_mem_free(wav);
    return ok ? XXEMUL_STATUS_OK : XXEMUL_STATUS_IO_ERROR;
}
