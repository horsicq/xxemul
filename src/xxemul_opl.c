/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* FM synthesis for the AdLib / Sound Blaster chip (YM3812, and the second bank
 * and four-operator voices of the YMF262). The device code keeps the register
 * file; this unit turns it into sound. Levels are in 3/16 dB steps, phases in
 * 1/1024 of a period, and one call makes one sample at the chip's own rate. */
#include "xxemul_internal.h"

#include <math.h>
#include <string.h>

enum { OPL_ATTACK, OPL_DECAY, OPL_SUSTAIN, OPL_RELEASE };
enum { OPL_SILENT = 511 };

static const uint8_t opl_multiple[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30}; /* doubled */
static const uint8_t opl_scale_level[16] = {0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64};
static const uint8_t opl_scale_shift[4] = {8, 1, 2, 0};
/* Extra envelope steps within a group of eight, by the low two rate bits. */
static const uint8_t opl_slow_steps[4] = {0xaa, 0xba, 0xee, 0xfe};
static const uint8_t opl_fast_steps[4] = {0x00, 0x88, 0xaa, 0xee};

static uint8_t slot_offset(unsigned slot)
{
    return (uint8_t)(slot / 6u * 8u + slot % 6u);
}

void xxemul_opl_synth_init(xxemul_opl_synth *synth)
{
    const double pi = 3.14159265358979323846;
    unsigned i;
    memset(synth, 0, sizeof(*synth));
    for (i = 0u; i < 256u; ++i) {
        synth->log_sine[i] = (uint16_t)floor(-log(sin((i + 0.5) * pi / 512.0)) / log(2.0) * 256.0 + 0.5);
        synth->power[i] = (uint16_t)(2.0 * floor(pow(2.0, (255.0 - i) / 256.0) * 1024.0 + 0.5));
    }
    for (i = 0u; i < 36u; ++i) {
        synth->op[i].level = OPL_SILENT;
        synth->op[i].stage = OPL_RELEASE;
    }
    synth->noise = 1u;
}

static void set_key(xxemul_opl_operator *op, unsigned source, int on)
{
    const uint8_t before = op->key;
    op->key = (uint8_t)(on ? before | source : before & ~source);
    if (!before && op->key) {
        op->stage = OPL_ATTACK;
        op->phase = 0u;
    } else if (before && !op->key) {
        op->stage = OPL_RELEASE;
    }
}

static int channel_is_second(const xxemul_dos_opl *chip, unsigned channel)
{
    const unsigned in_bank = channel % 9u;
    return chip->opl3 && in_bank >= 3u && in_bank < 6u && ((chip->regs[1][4] >> (in_bank - 3u + (channel >= 9u ? 3u : 0u))) & 1u);
}

/* Follow the key bits. Called on each register write too, so that a note
 * released and struck again between two samples starts anew. */
void xxemul_opl_synth_keys(xxemul_opl_synth *synth, const xxemul_dos_opl *chip)
{
    const uint8_t drums = chip->regs[0][0xbd];
    const int rhythm = (drums & 0x20u) != 0u;
    unsigned channel, slot;
    for (channel = 0u; channel < 18u; ++channel) {
        const unsigned lead = channel_is_second(chip, channel) ? channel - 3u : channel;
        const int on = (channel < 9u || chip->opl3) && (chip->regs[lead / 9u][0xb0u + lead % 9u] & 0x20u) != 0u;
        slot = channel / 3u * 6u + channel % 3u;
        set_key(&synth->op[slot], 1u, on);
        set_key(&synth->op[slot + 3u], 1u, on);
    }
    set_key(&synth->op[12], 2u, rhythm && (drums & 0x10u)); /* bass drum: both operators */
    set_key(&synth->op[15], 2u, rhythm && (drums & 0x10u));
    set_key(&synth->op[13], 2u, rhythm && (drums & 0x01u)); /* hi-hat */
    set_key(&synth->op[16], 2u, rhythm && (drums & 0x08u)); /* snare */
    set_key(&synth->op[14], 2u, rhythm && (drums & 0x04u)); /* tom */
    set_key(&synth->op[17], 2u, rhythm && (drums & 0x02u)); /* cymbal */
}

static void advance_envelope(xxemul_opl_operator *op, uint32_t clock, const uint8_t *regs, unsigned offset, unsigned key_code)
{
    const uint8_t mode = regs[0x20u + offset], attack_decay = regs[0x60u + offset], sustain_release = regs[0x80u + offset];
    const unsigned sustain = (sustain_release >> 4u) == 15u ? 496u : (unsigned)(sustain_release >> 4u) * 16u;
    unsigned rate, step = 0u, high, low;
    if (op->stage == OPL_DECAY && op->level >= sustain) op->stage = OPL_SUSTAIN;
    switch (op->stage) {
        case OPL_ATTACK: rate = attack_decay >> 4u; break;
        case OPL_DECAY: rate = attack_decay & 15u; break;
        case OPL_SUSTAIN: rate = (mode & 0x20u) ? 0u : sustain_release & 15u; break;
        default: rate = sustain_release & 15u; break;
    }
    if (!rate) return;
    rate = rate * 4u + ((mode & 0x10u) ? key_code : key_code >> 2u);
    if (rate > 63u) rate = 63u;
    high = rate >> 2u; low = rate & 3u;
    if (op->stage == OPL_ATTACK && high == 15u) {
        op->level = 0u;
        op->stage = OPL_DECAY;
        return;
    }
    if (high < 13u) {
        const unsigned shift = 12u - high;
        if ((clock & ((1u << shift) - 1u)) == 0u) step = (opl_slow_steps[low] >> ((clock >> shift) & 7u)) & 1u;
    } else {
        step = 1u << (high - 13u);
        if (high < 15u && ((opl_fast_steps[low] >> (clock & 7u)) & 1u)) step *= 2u;
    }
    if (!step) return;
    if (op->stage == OPL_ATTACK) {
        const int level = (int)op->level - (int)(((op->level + 1u) * step + 7u) >> 3u);
        op->level = (uint16_t)(level > 0 ? level : 0);
        if (!op->level) op->stage = OPL_DECAY;
    } else {
        op->level = (uint16_t)(op->level + step > OPL_SILENT ? OPL_SILENT : op->level + step);
    }
}

/* One waveform value: attenuation of the sine table plus the envelope, then
 * back from logarithm to level (13 bits with the sign). */
static int waveform(const xxemul_opl_synth *synth, unsigned wave, unsigned phase, unsigned attenuation)
{
    unsigned value, negative = 0u;
    phase &= 1023u;
    if (wave == 4u || wave == 5u) { /* double speed in the first half */
        if (phase & 512u) return 0;
        phase = (phase * 2u) & 1023u;
        wave = wave == 4u ? 0u : 2u;
    }
    if (wave == 6u) {
        value = 0u;
        negative = phase & 512u;
    } else if (wave == 7u) {
        negative = phase & 512u;
        value = (negative ? 1023u - phase : phase) * 8u;
    } else {
        if (wave == 1u && (phase & 512u)) return 0;
        if (wave == 3u && (phase & 256u)) return 0;
        value = synth->log_sine[(phase & 256u) ? 255u - (phase & 255u) : phase & 255u];
        negative = wave == 0u ? phase & 512u : 0u;
    }
    value += attenuation * 8u;
    if (value >= 13u * 256u) return 0;
    value = (unsigned)synth->power[value & 255u] >> (value >> 8u);
    return negative ? -(int)value : (int)value;
}

int xxemul_opl_synth_sample(xxemul_opl_synth *synth, const xxemul_dos_opl *chip)
{
    const uint8_t drums = chip->regs[0][0xbd];
    const int rhythm = (drums & 0x20u) != 0u;
    const unsigned slots = chip->opl3 ? 36u : 18u;
    const unsigned tremolo_step = (synth->clock >> 6u) % 210u;
    const unsigned tremolo = (tremolo_step < 105u ? tremolo_step : 209u - tremolo_step) >> ((drums & 0x80u) ? 2u : 4u);
    const unsigned vibrato_step = (synth->clock >> 10u) & 7u;
    unsigned attenuation[36], phase[36], slot, channel;
    int total = 0;

    xxemul_opl_synth_keys(synth, chip);
    for (slot = 0u; slot < slots; ++slot) {
        xxemul_opl_operator *op = &synth->op[slot];
        const unsigned bank = slot / 18u, local = slot % 18u, offset = slot_offset(local);
        const uint8_t *regs = chip->regs[bank];
        unsigned own = local / 6u * 3u + local % 3u;
        const uint8_t mode = regs[0x20u + offset], total_level = regs[0x40u + offset];
        unsigned number, block, key_code, scale;
        int bent;
        if (channel_is_second(chip, bank * 9u + own)) own -= 3u;
        number = regs[0xa0u + own] | ((regs[0xb0u + own] & 3u) << 8u);
        block = (regs[0xb0u + own] >> 2u) & 7u;
        key_code = block * 2u | ((number >> ((chip->regs[0][8] & 0x40u) ? 8u : 9u)) & 1u);
        scale = opl_scale_level[number >> 6u] * 4u;
        scale = scale > (8u - block) * 32u ? (scale - (8u - block) * 32u) >> opl_scale_shift[total_level >> 6u] : 0u;
        advance_envelope(op, synth->clock, regs, offset, key_code);
        attenuation[slot] = op->level + (total_level & 63u) * 4u + scale + ((mode & 0x80u) ? tremolo : 0u);
        phase[slot] = op->phase >> 9u;
        bent = (int)number;
        if ((mode & 0x40u) && (vibrato_step & 3u)) {
            int depth = (int)(number >> 7u);
            if (vibrato_step & 1u) depth >>= 1;
            if (!(drums & 0x40u)) depth >>= 1;
            bent += (vibrato_step & 4u) ? -depth : depth;
        }
        op->phase = (op->phase + ((((uint32_t)bent << block) >> 1u) * opl_multiple[mode & 15u] >> 1u)) & 0x7ffffu;
    }
    if (rhythm) { /* hi-hat, snare and cymbal share two phases and the noise */
        const unsigned hat = phase[13], cymbal = phase[17], noise = synth->noise & 1u;
        const unsigned ring = ((hat >> 2u ^ hat >> 7u) | (hat >> 3u ^ cymbal >> 5u) | (cymbal >> 3u ^ cymbal >> 5u)) & 1u;
        phase[13] = ring << 9u | ((ring ^ noise) ? 0xd0u : 0x34u);
        phase[16] = (hat >> 8u & 1u) << 9u | ((hat >> 8u & 1u) ^ noise) << 8u;
        phase[17] = ring << 9u | 0x80u;
    }
    synth->noise = synth->noise >> 1u | ((synth->noise ^ synth->noise >> 14u) & 1u) << 22u;
    ++synth->clock;

#define OPL_OUT(index, modulation) \
    (attenuation[index] >= OPL_SILENT ? 0 : waveform(synth, wave[(index) >= first + 3u], phase[index] + (unsigned)(modulation), attenuation[index]))
    for (channel = 0u; channel < slots / 2u; ++channel) {
        const unsigned bank = channel / 9u, local = channel % 9u;
        const unsigned first = channel / 3u * 6u + channel % 3u, second = first + 3u;
        const uint8_t *regs = chip->regs[bank];
        const uint8_t control = regs[0xc0u + local];
        const unsigned feedback = (control >> 1u) & 7u;
        const unsigned wave_mask = chip->opl3 ? 7u : (chip->regs[0][1] & 0x20u) ? 3u : 0u;
        const unsigned wave[2] = {regs[0xe0u + slot_offset(first % 18u)] & wave_mask, regs[0xe0u + slot_offset(second % 18u)] & wave_mask};
        xxemul_opl_operator *op = &synth->op[first];
        int modulator, output;
        if (rhythm && (channel == 7u || channel == 8u)) { /* four single-operator drums, twice as loud */
            total += 2 * (OPL_OUT(first, 0) + OPL_OUT(second, 0));
            continue;
        }
        if (channel_is_second(chip, channel)) continue; /* sounded with its first pair below */
        if (attenuation[first] >= OPL_SILENT && attenuation[second] >= OPL_SILENT &&
            !(channel + 3u < slots / 2u && channel_is_second(chip, channel + 3u))) {
            op->last[0] = op->last[1] = 0;
            continue;
        }
        modulator = OPL_OUT(first, feedback ? (op->last[0] + op->last[1]) >> (9u - feedback) : 0);
        op->last[1] = op->last[0];
        op->last[0] = (int16_t)modulator;
        if (local < 3u && channel_is_second(chip, channel + 3u)) {
            const unsigned third = first + 6u, fourth = first + 9u;
            const unsigned kind = (control & 1u) * 2u + (regs[0xc3u + local] & 1u);
            const unsigned wave3 = regs[0xe0u + slot_offset(third % 18u)] & 7u, wave4 = regs[0xe0u + slot_offset(fourth % 18u)] & 7u;
            const int two = OPL_OUT(second, kind < 2u ? modulator : 0);
            const int three = attenuation[third] >= OPL_SILENT ? 0
                : waveform(synth, wave3, phase[third] + (unsigned)(kind == 1u ? 0 : two), attenuation[third]);
            const int four = attenuation[fourth] >= OPL_SILENT ? 0
                : waveform(synth, wave4, phase[fourth] + (unsigned)(kind == 3u ? 0 : three), attenuation[fourth]);
            output = four + (kind == 1u ? two : kind == 2u ? modulator : kind == 3u ? modulator + three : 0);
        } else if (rhythm && channel == 6u) {
            output = 2 * OPL_OUT(second, (control & 1u) ? 0 : modulator);
        } else {
            output = OPL_OUT(second, (control & 1u) ? 0 : modulator) + ((control & 1u) ? modulator : 0);
        }
        if (chip->opl3 && !(control & 0x30u)) output = 0; /* neither speaker selected */
        total += output;
    }
#undef OPL_OUT
    return total;
}
