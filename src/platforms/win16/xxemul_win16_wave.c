/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"
#include "xxemul_win16_messages.h"

#include <xxemul/xxemul_audio.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One wave output device. Playback follows the guest clock: every call brings the position up to
 * now, so the program sees real progress even when no host sound device is attached. */

enum {
    WAVE_GET_DEV_CAPS = 402, WAVE_GET_ERROR_TEXT = 403, WAVE_OPEN = 404, WAVE_CLOSE = 405, WAVE_PREPARE = 406,
    WAVE_UNPREPARE = 407, WAVE_WRITE = 408, WAVE_PAUSE = 409, WAVE_RESTART = 410, WAVE_RESET = 411,
    WAVE_GET_POSITION = 412, WAVE_GET_VOLUME = 415, WAVE_SET_VOLUME = 416, WAVE_GET_ID = 420,

    MMSYSERR_BADDEVICEID = 2, MMSYSERR_ALLOCATED = 4, MMSYSERR_INVALHANDLE = 5, MMSYSERR_NOMEM = 7,
    MMSYSERR_INVALPARAM = 11, WAVERR_BADFORMAT = 32, WAVERR_STILLPLAYING = 33, WAVERR_UNPREPARED = 34,

    WAVE_HANDLE = 0x0a00, WAVE_MAPPER = 0xffff, WAVE_FORMAT_PCM = 1, WAVE_FORMAT_QUERY = 1, WAVE_ALL_FORMATS = 0xfff,
    WAVECAPS_VOLUME = 4, WAVECAPS_LRVOLUME = 8, WAVECAPS_SIZE = 48,
    WHDR_DONE = 1, WHDR_PREPARED = 2, WHDR_BEGINLOOP = 4, WHDR_ENDLOOP = 8, WHDR_INQUEUE = 16, WAVEHDR_SIZE = 32,
    TIME_MILLISECONDS = 1, TIME_SAMPLES = 2, TIME_BYTES = 4,
    CALLBACK_WINDOW = 1, CALLBACK_TASK = 2, CALLBACK_FUNCTION = 3,
    WOM_OPEN = 0x3bb, WOM_CLOSE = 0x3bc, WOM_DONE = 0x3bd,
    QUEUE_CAPACITY = 64, CALLBACK_CAPACITY = 128
};

struct wave_block {
    uint32_t header, data, length, flags, loops;
};

struct win16_wave {
    struct wave_block queue[QUEUE_CAPACITY];
    unsigned count, loop_start; /* queue[0] up to loop_start are done while a loop runs */
    unsigned current;
    uint32_t offset;            /* byte position inside the current block */
    uint64_t frames;            /* frames played since the open or reset */
    uint64_t output_fraction;
    uint32_t rate, last_tick, tick_remainder, instance, callback;
    uint16_t block_align, bits, channels;
    uint8_t open, paused, callback_kind;
    uint32_t volume;
    struct { uint16_t message; uint32_t header, procedure, instance; } calls[CALLBACK_CAPACITY];
    unsigned call_count;
};

static struct win16_wave *wave_state(xxemul_win16 *process)
{
    if (!process->wave) {
        process->wave = calloc(1u, sizeof(*process->wave));
        if (process->wave) {
            process->wave->volume = UINT32_MAX;
            process->wave->last_tick = (uint32_t)process->clock_elapsed_ms;
        }
    }
    return process->wave;
}

void win16_wave_destroy(xxemul_win16 *process)
{
    free(process->wave);
    process->wave = NULL;
}

static void notify(xxemul_win16 *process, struct win16_wave *wave, uint16_t message, uint32_t header)
{
    if (wave->callback_kind == CALLBACK_WINDOW || wave->callback_kind == CALLBACK_TASK) {
        win16_message posted = {wave->callback_kind == CALLBACK_WINDOW ? (uint16_t)wave->callback : 0u, message, WAVE_HANDLE, header,
                                (uint32_t)process->clock_elapsed_ms, 0, 0, 0};
        (void)win16_messages_post(&process->messages, &posted);
    } else if (wave->callback_kind == CALLBACK_FUNCTION && wave->call_count < CALLBACK_CAPACITY) {
        wave->calls[wave->call_count].message = message;
        wave->calls[wave->call_count].header = header;
        wave->calls[wave->call_count].instance = wave->instance;
        wave->calls[wave->call_count++].procedure = wave->callback;
    }
}

static void complete_first(xxemul_win16 *process, struct win16_wave *wave)
{
    uint32_t address = wave->queue[0].header;
    uint8_t *header = win16_guest_pointer(process, address, WAVEHDR_SIZE, 1);
    if (header) win16_put32(header + 16u, (win16_u32(header + 16u) & ~(uint32_t)WHDR_INQUEUE) | WHDR_DONE);
    --wave->count;
    memmove(wave->queue, wave->queue + 1u, wave->count * sizeof(*wave->queue));
    notify(process, wave, WOM_DONE, address);
}

/* Move past the block that just ended. A loop spans the blocks from BEGINLOOP to ENDLOOP. */
static void next_block(xxemul_win16 *process, struct win16_wave *wave)
{
    struct wave_block *block = &wave->queue[wave->current];
    struct wave_block *start = &wave->queue[wave->loop_start];
    wave->offset = 0u;
    if ((block->flags & WHDR_ENDLOOP) && (start->flags & WHDR_BEGINLOOP) && start->loops > 1u) {
        if (start->loops != UINT32_MAX) --start->loops;
        wave->current = wave->loop_start;
        return;
    }
    if ((start->flags & WHDR_BEGINLOOP) && !(block->flags & WHDR_ENDLOOP) && wave->current + 1u < wave->count) {
        ++wave->current; /* The loop's blocks finish together. */
        return;
    }
    for (unsigned finished = wave->current + 1u; finished; --finished) complete_first(process, wave);
    wave->current = wave->loop_start = 0u;
}

static int32_t channel_sample(const struct win16_wave *wave, const uint8_t *frame, unsigned channel)
{
    int32_t value = wave->bits == 16u ? (int16_t)win16_u16(frame + 2u * channel) : ((int32_t)frame[channel] - 128) * 256;
    uint32_t volume = channel ? wave->volume >> 16u : wave->volume & UINT16_MAX;
    return (int32_t)((int64_t)value * volume / UINT16_MAX);
}

static int16_t frame_sample(const xxemul_win16 *process, const struct win16_wave *wave)
{
    const struct wave_block *block = &wave->queue[wave->current];
    if (wave->offset + wave->block_align > block->length) return 0;
    /* Huge blocks advance through consecutive selectors. */
    uint32_t position = (block->data & UINT16_MAX) + wave->offset;
    uint32_t address = (block->data & UINT32_C(0xffff0000)) + ((position >> 16u) * 8u << 16u) + (position & UINT16_MAX);
    const uint8_t *frame = win16_guest_pointer(process, address, wave->block_align, 0);
    if (!frame) return 0;
    int32_t left = channel_sample(wave, frame, 0u);
    return (int16_t)(wave->channels == 2u ? (left + channel_sample(wave, frame, 1u)) / 2 : left);
}

void win16_wave_update(xxemul_win16 *process)
{
    struct win16_wave *wave = process->cpu->audio ? wave_state(process) : process->wave;
    if (!wave) return;
    uint32_t now = win16_tick_count(process);
    uint32_t elapsed = now - wave->last_tick;
    wave->last_tick = now;
    if (elapsed > 10000u) elapsed = 10000u;
    const uint32_t output_rate = XXEMUL_AUDIO_SAMPLE_RATE;
    /* An attached sound device gets a steady stream, with silence between sounds. */
    for (uint32_t produced = elapsed * (output_rate / 1000u); produced; --produced) {
        if (!wave->open || wave->paused || !wave->count) {
            if (!process->cpu->audio) break;
            xxemul_audio_push(process->cpu, 0);
            continue;
        }
        if (process->cpu->audio) xxemul_audio_push(process->cpu, frame_sample(process, wave));
        wave->output_fraction += wave->rate;
        while (wave->output_fraction >= output_rate && wave->count) {
            wave->output_fraction -= output_rate;
            ++wave->frames;
            wave->offset += wave->block_align;
            if (wave->offset + wave->block_align > wave->queue[wave->current].length) next_block(process, wave);
        }
    }
}

/* Call the program's wave procedure from an API gate: it returns to the gate, which then runs the API. */
xxemul_status win16_wave_callback(xxemul_win16 *process, int *callback)
{
    struct win16_wave *wave = process->wave;
    *callback = 0;
    if (!wave) return XXEMUL_STATUS_OK;
    win16_wave_update(process);
    if (!wave->call_count) return XXEMUL_STATUS_OK;
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t message = wave->calls[0].message;
    uint32_t header = wave->calls[0].header, procedure = wave->calls[0].procedure, instance = wave->calls[0].instance;
    --wave->call_count;
    memmove(wave->calls, wave->calls + 1u, wave->call_count * sizeof(wave->calls[0]));
    if (!win16_guest_code(process, procedure)) return XXEMUL_STATUS_OK;
    enum { FRAME_SIZE = 20 };
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    uint8_t *frame = sp >= FRAME_SIZE ? win16_guest_pointer(process, (uint32_t)state->segment[XXEMUL_X86_SS] << 16u |
                                                            (uint16_t)(sp - FRAME_SIZE), FRAME_SIZE, 1) : NULL;
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_put16(frame, (uint16_t)state->ip);
    win16_put16(frame + 2u, state->segment[XXEMUL_X86_CS]);
    win16_put32(frame + 4u, 0u);
    win16_put32(frame + 8u, header);
    win16_put32(frame + 12u, instance);
    win16_put16(frame + 16u, message);
    win16_put16(frame + 18u, WAVE_HANDLE);
    if (!win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(procedure >> 16u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (uint16_t)(sp - FRAME_SIZE);
    state->ip = (uint16_t)procedure;
    *callback = 1;
    return XXEMUL_STATUS_OK;
}

static uint32_t open_wave(xxemul_win16 *process, const uint8_t *args)
{
    uint32_t flags = win16_u32(args);
    const uint8_t *format = win16_guest_pointer(process, win16_u32(args + 12u), 16u, 0);
    uint16_t device = win16_u16(args + 16u);
    if (device && device != WAVE_MAPPER) return MMSYSERR_BADDEVICEID;
    if (!format) return MMSYSERR_INVALPARAM;
    uint16_t channels = win16_u16(format + 2u), bits = win16_u16(format + 14u);
    uint32_t rate = win16_u32(format + 4u);
    if (win16_u16(format) != WAVE_FORMAT_PCM || !channels || channels > 2u || (bits != 8u && bits != 16u) ||
        rate < 1000u || rate > 96000u) return WAVERR_BADFORMAT;
    if (flags & WAVE_FORMAT_QUERY) return 0u;
    struct win16_wave *wave = wave_state(process);
    if (!wave) return MMSYSERR_NOMEM;
    if (wave->open) return MMSYSERR_ALLOCATED;
    uint8_t *handle = win16_guest_pointer(process, win16_u32(args + 18u), 2u, 1);
    if (!handle) return MMSYSERR_INVALPARAM;
    win16_put16(handle, WAVE_HANDLE);
    wave->open = 1u;
    wave->paused = 0u;
    wave->count = wave->current = wave->loop_start = 0u;
    wave->offset = 0u;
    wave->frames = wave->output_fraction = 0u;
    wave->rate = rate;
    wave->channels = channels;
    wave->bits = bits;
    wave->block_align = (uint16_t)(channels * bits / 8u);
    wave->instance = win16_u32(args + 4u);
    wave->callback = win16_u32(args + 8u);
    wave->callback_kind = (uint8_t)(flags >> 16u & 7u);
    wave->last_tick = win16_tick_count(process);
    notify(process, wave, WOM_OPEN, 0u);
    return 0u;
}

static uint32_t write_block(xxemul_win16 *process, struct win16_wave *wave, uint32_t address)
{
    uint8_t *header = win16_guest_pointer(process, address, WAVEHDR_SIZE, 1);
    if (!header) return MMSYSERR_INVALPARAM;
    uint32_t flags = win16_u32(header + 16u);
    if (!(flags & WHDR_PREPARED)) return WAVERR_UNPREPARED;
    if (flags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    if (wave->count == QUEUE_CAPACITY) return MMSYSERR_NOMEM;
    flags = (flags & ~(uint32_t)WHDR_DONE) | WHDR_INQUEUE;
    win16_put32(header + 16u, flags);
    wave->queue[wave->count++] = (struct wave_block){address, win16_u32(header), win16_u32(header + 4u), flags, win16_u32(header + 20u)};
    if (wave->count == 1u) wave->last_tick = win16_tick_count(process);
    while (wave->count && wave->queue[wave->current].length < wave->block_align) {
        wave->queue[wave->current].loops = 0u;
        next_block(process, wave);
    }
    return 0u;
}

static uint32_t get_position(const xxemul_win16 *process, const struct win16_wave *wave, uint32_t address)
{
    uint8_t *time = win16_guest_pointer(process, address, 6u, 1);
    if (!time) return MMSYSERR_INVALPARAM;
    uint64_t value;
    switch (win16_u16(time)) {
        case TIME_MILLISECONDS: value = wave->frames * 1000u / wave->rate; break;
        case TIME_SAMPLES: value = wave->frames; break;
        default:
            win16_put16(time, TIME_BYTES);
            value = wave->frames * wave->block_align;
            break;
    }
    win16_put32(time + 2u, (uint32_t)value);
    return 0u;
}

xxemul_status win16_wave_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    struct win16_wave *wave = wave_state(process);
    if (!wave) return XXEMUL_STATUS_OUT_OF_MEMORY;
    win16_wave_update(process);
    *value = 0u;
    if (ordinal == WAVE_OPEN) {
        *value = open_wave(process, args);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == WAVE_GET_DEV_CAPS) {
        static const char name[] = "Wave output";
        uint8_t caps[WAVECAPS_SIZE] = {0};
        uint16_t device = win16_u16(args + 6u), size = win16_u16(args);
        if (device && device != WAVE_MAPPER) { *value = MMSYSERR_BADDEVICEID; return XXEMUL_STATUS_OK; }
        if (size > sizeof(caps)) size = sizeof(caps);
        uint8_t *target = win16_guest_pointer(process, win16_u32(args + 2u), size, 1);
        if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
        win16_put16(caps, 1u);
        win16_put16(caps + 2u, 2u);
        win16_put16(caps + 4u, 0x030au);
        memcpy(caps + 6u, name, sizeof(name));
        win16_put32(caps + 38u, WAVE_ALL_FORMATS);
        win16_put16(caps + 42u, 2u);
        win16_put32(caps + 44u, WAVECAPS_VOLUME | WAVECAPS_LRVOLUME);
        memcpy(target, caps, size);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == WAVE_GET_ERROR_TEXT) {
        uint16_t size = win16_u16(args);
        char *target = size ? (char *)win16_guest_pointer(process, win16_u32(args + 2u), size, 1) : NULL;
        if (!target) *value = MMSYSERR_INVALPARAM;
        else snprintf(target, size, "Wave output error %u.", (unsigned)win16_u16(args + 6u));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == WAVE_GET_VOLUME || ordinal == WAVE_SET_VOLUME) {
        if (ordinal == WAVE_SET_VOLUME) {
            wave->volume = win16_u32(args);
            return XXEMUL_STATUS_OK;
        }
        uint8_t *target = win16_guest_pointer(process, win16_u32(args), 4u, 1);
        if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
        win16_put32(target, wave->volume);
        return XXEMUL_STATUS_OK;
    }

    unsigned handle_offset = ordinal == WAVE_GET_ID ? 4u :
        ordinal == WAVE_CLOSE || ordinal == WAVE_PAUSE || ordinal == WAVE_RESTART || ordinal == WAVE_RESET ? 0u : 6u;
    if (!wave->open || win16_u16(args + handle_offset) != WAVE_HANDLE) {
        *value = MMSYSERR_INVALHANDLE;
        return XXEMUL_STATUS_OK;
    }
    switch (ordinal) {
        case WAVE_CLOSE:
            if (wave->count) { *value = WAVERR_STILLPLAYING; break; }
            wave->open = 0u;
            notify(process, wave, WOM_CLOSE, 0u);
            break;
        case WAVE_PREPARE: case WAVE_UNPREPARE: {
            uint8_t *header = win16_guest_pointer(process, win16_u32(args + 2u), WAVEHDR_SIZE, 1);
            if (!header) { *value = MMSYSERR_INVALPARAM; break; }
            uint32_t flags = win16_u32(header + 16u);
            if (flags & WHDR_INQUEUE) { *value = ordinal == WAVE_UNPREPARE ? WAVERR_STILLPLAYING : 0u; break; }
            win16_put32(header + 16u, ordinal == WAVE_PREPARE ? flags | WHDR_PREPARED : flags & ~(uint32_t)WHDR_PREPARED);
            break;
        }
        case WAVE_WRITE: *value = write_block(process, wave, win16_u32(args + 2u)); break;
        case WAVE_PAUSE: wave->paused = 1u; break;
        case WAVE_RESTART: wave->paused = 0u; break;
        case WAVE_RESET:
            while (wave->count) complete_first(process, wave);
            wave->current = wave->loop_start = 0u;
            wave->offset = 0u;
            wave->frames = 0u;
            wave->paused = 0u;
            break;
        case WAVE_GET_POSITION: *value = get_position(process, wave, win16_u32(args + 2u)); break;
        case WAVE_GET_ID: {
            uint8_t *target = win16_guest_pointer(process, win16_u32(args), 2u, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            win16_put16(target, 0u);
            break;
        }
        default: break; /* BreakLoop, pitch, and rate changes have no effect. */
    }
    return XXEMUL_STATUS_OK;
}
