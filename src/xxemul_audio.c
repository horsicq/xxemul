#include "xxemul_internal.h"
#if XXEMUL_ENABLE_WIN16
#include "platforms/win16/xxemul_win16.h"
#endif

#include <string.h>
#include <xxemul/xxemul_audio.h>
#include <xxfclib/io/xx_io.h>
#include <xxfclib/memory/xx_memory.h>

enum {
    AUDIO_CAPACITY = 8192,
    PIT_HZ = XXEMUL_DOS_AUDIO_PIT_HZ,
    SPEAKER_LEVEL = 8192
};

struct xxemul_audio_state {
    int16_t frames[AUDIO_CAPACITY];
    size_t read_position;
    size_t length;
    uint32_t sample_fraction;
    uint32_t pulse_fraction;
    int32_t pulse_dc;
    uint32_t fm_fraction;
    int32_t fm_previous, fm_current;
    xxemul_opl_synth fm;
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
        xxemul_opl_synth_init(&emulator->audio->fm);
    }
    return XXEMUL_STATUS_OK;
}

size_t xxemul_audio_read(xxemul *emulator, int16_t *samples, size_t frames)
{
    if (!emulator || !emulator->audio || !samples || emulator->in_step) return 0;
    xxemul_audio_state *audio = emulator->audio;
#if XXEMUL_ENABLE_WIN16
    if (emulator->win16) win16_wave_update(emulator->win16);
#endif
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

void xxemul_audio_push(xxemul *emulator, int16_t sample)
{
    if (emulator->audio) push_sample(emulator->audio, sample);
}

/* The sound card's share of one PCM sample. The DAC counts only while the DSP
 * speaker is on (D1h), as on a Sound Blaster 2.0. */
static int32_t card_sample(xxemul *emulator)
{
    xxemul_audio_state *audio = emulator->audio;
    int32_t value = 0;
    if (emulator->dos_opl.enabled) {
        audio->fm_fraction += XXEMUL_OPL_RATE;
        while (audio->fm_fraction >= XXEMUL_AUDIO_SAMPLE_RATE) {
            audio->fm_fraction -= XXEMUL_AUDIO_SAMPLE_RATE;
            audio->fm_previous = audio->fm_current;
            audio->fm_current = xxemul_opl_synth_sample(&audio->fm, &emulator->dos_opl);
        }
        value = 2 * (audio->fm_previous + (int32_t)((int64_t)(audio->fm_current - audio->fm_previous) * audio->fm_fraction / XXEMUL_AUDIO_SAMPLE_RATE));
    }
    if (emulator->dos_sb.speaker) value += emulator->dos_sb.dac * 128;
    return value;
}

static void mix_sample(xxemul *emulator, int32_t speaker)
{
    int32_t value = speaker + card_sample(emulator);
    push_sample(emulator->audio, (int16_t)(value > INT16_MAX ? INT16_MAX : value < INT16_MIN ? INT16_MIN : value));
}

void xxemul_dos_audio_opl_written(xxemul *emulator)
{
    if (emulator->audio) xxemul_opl_synth_keys(&emulator->audio->fm, &emulator->dos_opl);
}

static bool speaker_high(const xxemul_pc_speaker *speaker, uint32_t phase)
{
    if (speaker->mode == 0u && speaker->access) return speaker->reload && phase >= speaker->reload;
    if (!speaker->reload || !(speaker->flags & 1u)) return true;
    if (speaker->mode == 2u) return phase != speaker->reload - 1u;
    return phase < (speaker->reload + 1u) / 2u;
}

static uint32_t speaker_advance_phase(const xxemul_pc_speaker *speaker, uint64_t clocks)
{
    uint64_t position = speaker->phase + clocks;
    if (speaker->mode != 0u) return (uint32_t)(position % speaker->reload);
    if (position < speaker->reload) return (uint32_t)position;
    /* OUT stays high after terminal count while the counter rolls over. */
    return speaker->reload + (uint16_t)(position - speaker->reload);
}

static uint32_t pulse_overlap(uint64_t left, uint64_t right, uint64_t start, uint64_t stop)
{
    if (left < start) left = start;
    if (right > stop) right = stop;
    return right > left ? (uint32_t)(right - left) : 0u;
}

static void advance_speaker(xxemul *emulator, uint64_t clocks)
{
    xxemul_pc_speaker *speaker = &emulator->pc_speaker;
    xxemul_audio_state *audio = emulator->audio;
    uint32_t start = speaker->phase;
    bool clock_speaker = speaker->reload && (speaker->flags & 1u);
    bool speaker_enabled = (speaker->flags & 2u) != 0;
    if (clock_speaker) speaker->phase = speaker_advance_phase(speaker, clocks);
    if (!audio || !clocks) return;

    uint64_t begin = audio->sample_fraction;
    uint64_t scaled = clocks * XXEMUL_AUDIO_SAMPLE_RATE + begin;
    uint64_t frames = scaled / PIT_HZ;
    /* Offline capture normally drains each instruction batch. A long idle
     * period can skip obsolete samples without losing oscillator phase. */
    uint64_t first = frames > AUDIO_CAPACITY ? frames - AUDIO_CAPACITY + 1u : 1u;
    if (speaker->mode == 0u && speaker->access) {
        uint64_t low_clocks = 0;
        if (speaker_enabled && !speaker_high(speaker, start)) {
            low_clocks = clocks;
            if (clock_speaker && low_clocks > speaker->reload - start)
                low_clocks = speaker->reload - start;
        }
        uint64_t stop = begin + low_clocks * XXEMUL_AUDIO_SAMPLE_RATE;
        /* Integrate pulse width across the PCM sample interval so short
         * pulses still contribute. Remove the speaker's DC offset. */
        for (uint64_t frame = first; frame <= frames; ++frame) {
            uint64_t end = frame * PIT_HZ;
            uint32_t low = pulse_overlap(end - PIT_HZ, end, begin, stop);
            if (frame == 1u) low += audio->pulse_fraction;
            int32_t level = -(int32_t)((uint64_t)low * SPEAKER_LEVEL * 256u / PIT_HZ);
            int32_t ac = level - audio->pulse_dc;
            audio->pulse_dc += ac / 256;
            mix_sample(emulator, ac / 256);
        }
        uint32_t low = pulse_overlap(frames * PIT_HZ, scaled, begin, stop);
        audio->pulse_fraction = frames ? low : audio->pulse_fraction + low;
    } else {
        audio->pulse_fraction = 0;
        audio->pulse_dc = 0;
        for (uint64_t frame = first; frame <= frames; ++frame) {
            int16_t sample = 0;
            if (clock_speaker && speaker_enabled) {
                uint64_t offset = (frame * PIT_HZ - begin + XXEMUL_AUDIO_SAMPLE_RATE - 1u) / XXEMUL_AUDIO_SAMPLE_RATE;
                uint32_t phase = (uint32_t)((start + offset) % speaker->reload);
                sample = speaker_high(speaker, phase) ? SPEAKER_LEVEL : -SPEAKER_LEVEL;
            }
            mix_sample(emulator, sample);
        }
    }
    audio->sample_fraction = (uint32_t)(scaled % PIT_HZ);
}

void xxemul_dos_audio_advance(xxemul *emulator, uint32_t clocks)
{
    advance_speaker(emulator, clocks);
}

void xxemul_dos_audio_step(xxemul *emulator)
{
    xxemul_dos_audio_advance(emulator, (uint32_t)xxemul_dos_clocks(emulator, 1u));
}

void xxemul_audio_idle(xxemul *emulator, size_t instruction_quanta)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step) return;
    /* Keep intermediate arithmetic in range even with adversarial callers. */
    const uint32_t step = xxemul_dos_clock_step(emulator);
    const uint64_t max_clocks = UINT64_MAX / XXEMUL_AUDIO_SAMPLE_RATE - PIT_HZ;
    uint64_t clocks = (uint64_t)instruction_quanta / XXEMUL_DOS_CLOCK_ONE;
    clocks = clocks > max_clocks / step ? max_clocks
        : clocks * step + (((uint64_t)instruction_quanta % XXEMUL_DOS_CLOCK_ONE * step) >> 20);
    advance_speaker(emulator, clocks < max_clocks ? clocks : max_clocks);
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
        if (speaker->mode != 0u && !(speaker->flags & 1u) && (value & 1u)) speaker->phase = 0;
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
        speaker->access = (mode == 0u || mode == 2u || mode == 3u) && !(value & 1u) ? access : 0u;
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
