/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The Atari ST around its 68000: bus, video, MFP 68901, keyboard processor,
 * YM2149 and floppy disks. Time is counted in 8 MHz CPU cycles, about four
 * for a bus access; lines, timers and transfers are events on that clock. */
#include "xxemul_atarist_machine.h"
#include "xxemul_atarist_tos.h"
#include <xxemul/xxemul_audio.h>
#include <xxemul/xxemul_devices.h>
#include <time.h>

static void update_interrupts(xxemul_atari *at);
static void schedule(xxemul_atari *at);
static void ym_run(xxemul_atari *at);

/* --- MFP ---------------------------------------------------------------- */

static void mfp_request(xxemul_atari *at, unsigned channel)
{
    if (at->h.ier & (1u << channel)) {
        at->h.ipr |= (uint16_t)(1u << channel);
        update_interrupts(at);
    }
}

/* An input line of the general port; an interrupt comes on the chosen edge. */
static void mfp_line(xxemul_atari *at, unsigned bit, int level)
{
    static const uint8_t channels[8] = {MFP_BUSY, MFP_DCD, MFP_CTS, MFP_BLITTER, MFP_ACIA, MFP_DISK, MFP_RING, MFP_MONO};
    uint8_t mask = (uint8_t)(1u << bit), old = at->h.gpip_in;
    at->h.gpip_in = (uint8_t)(level ? old | mask : old & ~mask);
    if (at->h.gpip_in != old && !!(at->h.aer & mask) == !!level) mfp_request(at, channels[bit]);
}

static int highest(uint32_t bits)
{
    int n = -1;
    while (bits) {
        bits >>= 1;
        ++n;
    }
    return n;
}

static int mfp_channel(const xxemul_atari *at)
{
    int channel = highest(at->h.ipr & at->h.imr);
    return channel > highest(at->h.isr) ? channel : -1;
}

static void update_interrupts(xxemul_atari *at)
{
    at->h.irq_level = mfp_channel(at) >= 0 ? 6 : at->h.vbl_pending ? 4 : at->h.hbl_pending ? 2 : 0;
}

static const uint8_t prescale[8] = {0, 4, 10, 16, 50, 64, 100, 200};

static void timer_start(const xxemul_atari *at, atari_timer *t, unsigned count)
{
    uint64_t tick = (uint64_t)prescale[t->control & 7] * ATARI_CLOCK * 256u / ATARI_MFP_CLOCK;
    t->period = tick * (t->reload ? t->reload : 256u);
    t->expiry = (at->h.clock << 8) + tick * (count ? count : 256u);
}

static uint8_t timer_count(const xxemul_atari *at, const atari_timer *t)
{
    uint64_t now = at->h.clock << 8, tick;
    if (!(t->control & 7)) return t->count;
    tick = (uint64_t)prescale[t->control & 7] * ATARI_CLOCK * 256u / ATARI_MFP_CLOCK;
    if (t->expiry <= now) return 1;
    return (uint8_t)((t->expiry - now + tick - 1u) / tick);
}

static void timer_control(xxemul_atari *at, atari_timer *t, uint8_t control)
{
    if (t->control == control) return;
    t->count = timer_count(at, t);
    t->control = control;
    t->expiry = ATARI_NEVER;
    if (control & 7) timer_start(at, t, t->count);
    schedule(at);
}

static void timer_data(atari_timer *t, uint8_t value)
{
    t->reload = value;
    if (!t->control) t->count = value;
    else if (t->control & 7)
        t->period = (uint64_t)prescale[t->control & 7] * ATARI_CLOCK * 256u / ATARI_MFP_CLOCK * (value ? value : 256u);
}

static const uint8_t timer_channel[4] = {MFP_TIMER_A, MFP_TIMER_B, MFP_TIMER_C, MFP_TIMER_D};

static void timer_event(xxemul_atari *at, unsigned index)
{
    atari_timer *t = &at->h.timer[index];
    if (t->control != 8) return;
    if (--t->count) return;
    t->count = t->reload;
    mfp_request(at, timer_channel[index]);
}

static uint8_t mfp_read(xxemul_atari *at, unsigned reg)
{
    atari_hardware *h = &at->h;
    switch (reg) {
        case 0: return (uint8_t)((h->gpip_in & ~h->ddr) | (h->gpip_out & h->ddr));
        case 1: return h->aer;
        case 2: return h->ddr;
        case 3: return (uint8_t)(h->ier >> 8);
        case 4: return (uint8_t)h->ier;
        case 5: return (uint8_t)(h->ipr >> 8);
        case 6: return (uint8_t)h->ipr;
        case 7: return (uint8_t)(h->isr >> 8);
        case 8: return (uint8_t)h->isr;
        case 9: return (uint8_t)(h->imr >> 8);
        case 10: return (uint8_t)h->imr;
        case 11: return h->vr;
        case 12: return h->timer[0].control;
        case 13: return h->timer[1].control;
        case 14: return (uint8_t)((h->timer[2].control << 4) | h->timer[3].control);
        case 15: case 16: case 17: case 18: return timer_count(at, &h->timer[reg - 15]);
        case 19: return h->scr;
        case 20: return h->ucr;
        case 21: return h->rsr;
        case 22: return h->tsr | 0x80u; /* the transmitter is always ready */
        case 23: return 0;
        default: return 0xff;
    }
}

static void mfp_write(xxemul_atari *at, unsigned reg, uint8_t value)
{
    atari_hardware *h = &at->h;
    switch (reg) {
        case 0: h->gpip_out = value; break;
        case 1: h->aer = value; break;
        case 2: h->ddr = value; break;
        case 3:
            h->ier = (uint16_t)((h->ier & 0xffu) | (value << 8));
            h->ipr &= h->ier;
            break;
        case 4:
            h->ier = (uint16_t)((h->ier & 0xff00u) | value);
            h->ipr &= h->ier;
            break;
        case 5: h->ipr &= (uint16_t)((value << 8) | 0xffu); break;
        case 6: h->ipr &= (uint16_t)(0xff00u | value); break;
        case 7: h->isr &= (uint16_t)((value << 8) | 0xffu); break;
        case 8: h->isr &= (uint16_t)(0xff00u | value); break;
        case 9: h->imr = (uint16_t)((h->imr & 0xffu) | (value << 8)); break;
        case 10: h->imr = (uint16_t)((h->imr & 0xff00u) | value); break;
        case 11:
            h->vr = value;
            if (!(value & 8)) h->isr = 0;
            break;
        case 12: timer_control(at, &h->timer[0], value & 15); break;
        case 13: timer_control(at, &h->timer[1], value & 15); break;
        case 14:
            timer_control(at, &h->timer[2], (value >> 4) & 7);
            timer_control(at, &h->timer[3], value & 7);
            break;
        case 15: case 16: case 17: case 18: timer_data(&h->timer[reg - 15], value); break;
        case 19: h->scr = value; break;
        case 20: h->ucr = value; break;
        case 21: h->rsr = value & 1; break;
        case 22: h->tsr = value & 0x7f; break;
        case 23: mfp_request(at, MFP_TX_EMPTY); break;
        default: break;
    }
    update_interrupts(at);
}

/* --- keyboard processor -------------------------------------------------- */

static void acia_update(xxemul_atari *at)
{
    int request = (at->h.kbd_full && (at->h.kbd_control & 0x80)) || (at->h.kbd_control & 0x60) == 0x20 || (at->h.midi_control & 0x60) == 0x20;
    mfp_line(at, 4, !request);
}

static void fifo_put(xxemul_atari *at, uint16_t value)
{
    atari_hardware *h = &at->h;
    if (h->fifo_count == ATARI_IKBD_FIFO) return;
    h->fifo[(h->fifo_head + h->fifo_count++) % ATARI_IKBD_FIFO] = value;
    if (h->kbd_event == ATARI_NEVER) {
        h->kbd_event = h->clock + ATARI_IKBD_BYTE;
        schedule(at);
    }
}

void atari_ikbd_send(xxemul_atari *at, const uint8_t *bytes, unsigned size)
{
    if (at->h.fifo_count + size > ATARI_IKBD_FIFO) return; /* whole packets only */
    while (size--) fifo_put(at, *bytes++);
}

int atari_ikbd_idle(const xxemul_atari *at)
{
    return !at->h.fifo_count && !at->h.kbd_full;
}

static void keyboard_event(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    uint16_t value;
    h->kbd_event = ATARI_NEVER;
    if (!h->fifo_count) return;
    if (h->kbd_full || h->output_paused) { /* wait for the reader instead of an overrun */
        h->kbd_event = h->clock + ATARI_IKBD_BYTE / 4;
        return;
    }
    value = h->fifo[h->fifo_head];
    h->fifo_head = (h->fifo_head + 1u) % ATARI_IKBD_FIFO;
    --h->fifo_count;
    if (value & 0x100) h->kbd_event = h->clock + (uint64_t)(value & 0xff) * (ATARI_CLOCK / 1000);
    else {
        h->kbd_data = (uint8_t)value;
        h->kbd_full = 1;
        acia_update(at);
        if (h->fifo_count) h->kbd_event = h->clock + ATARI_IKBD_BYTE;
    }
}

static int clamp(int value, int low, int high)
{
    return value < low ? low : value > high ? high : value;
}

static void mouse_flush(xxemul_atari *at, int force)
{
    atari_hardware *h = &at->h;
    while (force || abs(h->mouse_dx) >= h->threshold_x || abs(h->mouse_dy) >= h->threshold_y) {
        int dx = clamp(h->mouse_dx, -127, 127), dy = clamp(h->mouse_dy, -127, 127);
        uint8_t packet[3];
        if (!dx && !dy && !force) break;
        packet[0] = (uint8_t)(0xf8 | ((h->buttons & 1) << 1) | ((h->buttons >> 1) & 1));
        packet[1] = (uint8_t)dx;
        packet[2] = (uint8_t)(h->mouse_y_up ? -dy : dy);
        atari_ikbd_send(at, packet, 3);
        h->mouse_dx -= dx;
        h->mouse_dy -= dy;
        force = 0;
    }
}

void atari_ikbd_mouse(xxemul_atari *at, int dx, int dy)
{
    atari_hardware *h = &at->h;
    dx = clamp(dx, -2000, 2000);
    dy = clamp(dy, -2000, 2000);
    if (h->mouse_mode == 2) {
        h->absolute_x = clamp(h->absolute_x + dx, 0, h->limit_x);
        h->absolute_y = clamp(h->absolute_y + (h->mouse_y_up ? -dy : dy), 0, h->limit_y);
    } else if (h->mouse_mode == 1) {
        h->mouse_dx = clamp(h->mouse_dx + dx, -2000, 2000);
        h->mouse_dy = clamp(h->mouse_dy + dy, -2000, 2000);
        if (h->fifo_count < 32) mouse_flush(at, 0);
    } else if (h->mouse_mode == 3) {
        for (; dx > 0; dx -= 8) atari_ikbd_key(at, 0x4d, 1), atari_ikbd_key(at, 0x4d, 0);
        for (; dx < 0; dx += 8) atari_ikbd_key(at, 0x4b, 1), atari_ikbd_key(at, 0x4b, 0);
        for (; dy > 0; dy -= 8) atari_ikbd_key(at, 0x50, 1), atari_ikbd_key(at, 0x50, 0);
        for (; dy < 0; dy += 8) atari_ikbd_key(at, 0x48, 1), atari_ikbd_key(at, 0x48, 0);
    }
}

/* The mouse and the joystick share port 0, and the right button is the fire
 * button of port 1. */
static void joystick_update(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    if (h->joystick_mode != 1) return;
    for (unsigned port = 0; port < 2; ++port) {
        uint8_t packet[2];
        if (h->joystick[port] == h->joystick_sent[port]) continue;
        if (!port && h->mouse_mode) continue;
        packet[0] = (uint8_t)(0xfe + port);
        packet[1] = h->joystick_sent[port] = h->joystick[port];
        atari_ikbd_send(at, packet, 2);
    }
}

void atari_ikbd_joystick(xxemul_atari *at, unsigned port, uint8_t state)
{
    at->h.joystick[port] = state;
    joystick_update(at);
}

void atari_ikbd_buttons(xxemul_atari *at, uint8_t buttons)
{
    atari_hardware *h = &at->h;
    uint8_t changed = h->buttons ^ buttons;
    if (!changed) return;
    h->buttons = buttons;
    if (changed & 1) h->absolute_buttons |= buttons & 1 ? 4 : 8;
    if (changed & 2) h->absolute_buttons |= buttons & 2 ? 1 : 2;
    if (h->mouse_action & 4) { /* the buttons are keys */
        if (changed & 1) atari_ikbd_key(at, 0x74, buttons & 1);
        if (changed & 2) atari_ikbd_key(at, 0x75, buttons & 2);
    } else if (h->mouse_mode == 1) mouse_flush(at, 1);
    else if (h->mouse_mode == 0 && h->joystick_mode) {
        if (changed & 1) atari_ikbd_joystick(at, 0, (uint8_t)((h->joystick[0] & 0x7f) | (buttons & 1 ? 0x80 : 0)));
        if (changed & 2) atari_ikbd_joystick(at, 1, (uint8_t)((h->joystick[1] & 0x7f) | (buttons & 2 ? 0x80 : 0)));
    }
}

void atari_ikbd_key(xxemul_atari *at, uint8_t scan, int pressed)
{
    uint8_t byte = (uint8_t)(scan | (pressed ? 0 : 0x80));
    uint32_t mask = 1u << (scan & 31);
    if (!scan || scan > 0x7f) return;
    if (pressed) at->h.keys_down[scan >> 5] |= mask;
    else {
        if (!(at->h.keys_down[scan >> 5] & mask)) return;
        at->h.keys_down[scan >> 5] &= ~mask;
    }
    atari_ikbd_send(at, &byte, 1);
}

/* Types a character of the US keyboard. */
int atari_type_character(xxemul_atari *at, uint8_t character, uint8_t scan)
{
    static const char plain[] = "\0\033" "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./";
    static const char shifted[] = "\0\0!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    unsigned shift = 0, control = 0;
    if (at->h.fifo_count > ATARI_IKBD_FIFO - 16) return 0;
    if (character) {
        const char *p;
        if (character == '\n') character = '\r';
        if (character == 127) scan = 0x53;
        else if (character == ' ') scan = 0x39;
        else if ((p = memchr(plain + 1, character, sizeof(plain) - 2)) != NULL) scan = (uint8_t)(p - plain);
        else if ((p = memchr(shifted + 1, character, sizeof(shifted) - 2)) != NULL) {
            scan = (uint8_t)(p - shifted);
            shift = 1;
        } else if (character < 27 && (p = memchr(plain + 1, character + 96, sizeof(plain) - 2)) != NULL) {
            scan = (uint8_t)(p - plain);
            control = 1;
        } else return 1; /* not on this keyboard */
    }
    if (!scan || scan > 0x7f) return 1;
    if (control) fifo_put(at, 0x1d);
    if (shift) fifo_put(at, 0x2a);
    fifo_put(at, scan);
    fifo_put(at, 0x100 + 15);
    fifo_put(at, scan | 0x80);
    if (shift) fifo_put(at, 0xaa);
    if (control) fifo_put(at, 0x9d);
    return 1;
}

static uint8_t bcd(int n)
{
    return (uint8_t)(((n / 10) << 4) | (n % 10));
}

static int from_bcd(uint8_t value) { return (value >> 4) * 10 + (value & 15); }

static void ikbd_command(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    const uint8_t *c = h->command;
    uint8_t reply[8];
    switch (c[0]) {
        case 0x80:
            if (c[1] != 1) break;
            h->fifo_count = 0;
            h->mouse_mode = 1;
            h->joystick_mode = 1;
            h->mouse_action = h->mouse_y_up = h->output_paused = 0;
            h->threshold_x = h->threshold_y = 1;
            h->mouse_dx = h->mouse_dy = 0;
            fifo_put(at, 0x100 + 60);
            fifo_put(at, 0xf1);
            break;
        case 0x07: h->mouse_action = c[1]; break;
        case 0x08: h->mouse_mode = 1; h->mouse_dx = h->mouse_dy = 0; break;
        case 0x09:
            h->mouse_mode = 2;
            h->limit_x = (c[1] << 8) | c[2];
            h->limit_y = (c[3] << 8) | c[4];
            h->absolute_x = clamp(h->absolute_x, 0, h->limit_x);
            h->absolute_y = clamp(h->absolute_y, 0, h->limit_y);
            break;
        case 0x0a: h->mouse_mode = 3; break;
        case 0x0b:
            h->threshold_x = c[1] ? c[1] : 1;
            h->threshold_y = c[2] ? c[2] : 1;
            break;
        case 0x0d:
            reply[0] = 0xf7;
            reply[1] = h->absolute_buttons;
            put16(reply + 2, (uint32_t)h->absolute_x);
            put16(reply + 4, (uint32_t)h->absolute_y);
            h->absolute_buttons = 0;
            atari_ikbd_send(at, reply, 6);
            break;
        case 0x0e:
            h->absolute_x = clamp((c[2] << 8) | c[3], 0, h->limit_x);
            h->absolute_y = clamp((c[4] << 8) | c[5], 0, h->limit_y);
            break;
        case 0x0f: h->mouse_y_up = 1; break;
        case 0x10: h->mouse_y_up = 0; break;
        case 0x11: break;
        case 0x12: h->mouse_mode = 0; break;
        case 0x13: h->output_paused = 1; break;
        case 0x14:
            h->joystick_mode = 1;
            h->mouse_mode = 0;
            h->joystick_sent[0] = h->joystick_sent[1] = 0;
            joystick_update(at);
            break;
        case 0x15:
            h->joystick_mode = 2;
            h->mouse_mode = 0;
            break;
        case 0x16:
            reply[0] = 0xfd;
            reply[1] = h->joystick[0];
            reply[2] = h->joystick[1];
            atari_ikbd_send(at, reply, 3);
            break;
        case 0x1a: h->joystick_mode = 0; break;
        case 0x1b: {
            struct tm set;
            memset(&set, 0, sizeof(set));
            set.tm_year = from_bcd(c[1]) + (from_bcd(c[1]) < 80 ? 100 : 0);
            set.tm_mon = clamp(from_bcd(c[2]), 1, 12) - 1;
            set.tm_mday = clamp(from_bcd(c[3]), 1, 31);
            set.tm_hour = from_bcd(c[4]) % 24;
            set.tm_min = from_bcd(c[5]) % 60;
            set.tm_sec = from_bcd(c[6]) % 60;
            set.tm_isdst = -1;
            h->clock_shift = (int64_t)mktime(&set) - (int64_t)time(NULL);
            break;
        }
        case 0x1c: {
            time_t now = (time_t)(time(NULL) + h->clock_shift);
            const struct tm *t = localtime(&now);
            reply[0] = 0xfc;
            reply[1] = bcd(t->tm_year % 100);
            reply[2] = bcd(t->tm_mon + 1);
            reply[3] = bcd(t->tm_mday);
            reply[4] = bcd(t->tm_hour);
            reply[5] = bcd(t->tm_min);
            reply[6] = bcd(t->tm_sec % 60);
            atari_ikbd_send(at, reply, 7);
            break;
        }
        case 0x20: h->command_skip = c[3]; break;
        case 0x21:
            memset(reply, 0, sizeof(reply));
            reply[0] = 0xf6;
            reply[1] = 0x20;
            atari_ikbd_send(at, reply, 8);
            break;
        default:
            if (c[0] >= 0x87 && c[0] <= 0x9a) { /* status inquiries */
                memset(reply, 0, sizeof(reply));
                reply[0] = 0xf6;
                reply[1] = c[0] & 0x7f;
                if (c[0] == 0x87) {
                    reply[1] = 7;
                    reply[2] = h->mouse_action;
                } else if (c[0] == 0x88 || c[0] == 0x89 || c[0] == 0x8a) {
                    reply[1] = (uint8_t)(h->mouse_mode == 2 ? 9 : h->mouse_mode == 3 ? 10 : 8);
                    put16(reply + 2, (uint32_t)h->limit_x);
                    put16(reply + 4, (uint32_t)h->limit_y);
                } else if (c[0] == 0x92) reply[2] = h->mouse_mode ? 0 : 0x12;
                atari_ikbd_send(at, reply, 8);
            }
            break;
    }
}

void atari_ikbd_write(xxemul_atari *at, uint8_t value)
{
    static const uint8_t sizes[0x23] = {1, 1, 1, 1, 1, 1, 1, 2, 1, 5, 3, 3, 3, 1, 6, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 7, 1, 7, 1, 1, 1, 1, 4, 3, 3};
    atari_hardware *h = &at->h;
    if (h->command_skip) {
        --h->command_skip;
        return;
    }
    if (!h->command_size) {
        h->command_need = value == 0x80 ? 2 : value < sizeof(sizes) ? sizes[value] : 1;
        if (value != 0x13 && h->output_paused) h->output_paused = 0; /* any command resumes */
    }
    h->command[h->command_size++] = value;
    if (h->command_size == h->command_need) {
        ikbd_command(at);
        h->command_size = 0;
    }
}

/* --- sound ---------------------------------------------------------------- */

static uint32_t ym_level(unsigned volume) /* 0-31, 1.5 dB a step */
{
    static const uint16_t steps[4] = {8192, 9742, 11585, 13777};
    return volume ? (uint32_t)steps[volume & 3] >> (7u - (volume >> 2)) : 0;
}

static void ym_run(xxemul_atari *at)
{
    atari_ym *ym = &at->h.ym;
    const uint8_t *r = ym->reg;
    uint64_t end = at->h.clock;
    if (!at->e->audio) {
        ym->clock = end;
        return;
    }
    for (; ym->clock + 32 <= end; ym->clock += 32) { /* the chip divides its 2 MHz by eight */
        uint32_t sum = 0;
        for (unsigned c = 0; c < 3; ++c) {
            uint32_t period = r[c * 2] | ((r[c * 2 + 1] & 15u) << 8);
            if (++ym->tone_count[c] >= (period ? period : 1u)) {
                ym->tone_count[c] = 0;
                ym->tone_level[c] ^= 1;
            }
        }
        ym->noise_divider ^= 1;
        if (ym->noise_divider && ++ym->noise_count >= ((r[6] & 31u) ? (r[6] & 31u) : 1u)) {
            ym->noise_count = 0;
            ym->noise = (ym->noise >> 1) | (((ym->noise ^ (ym->noise >> 3)) & 1u) << 16);
        }
        {
            uint32_t period = r[11] | ((uint32_t)r[12] << 8);
            if (++ym->env_count >= (period ? period : 1u)) {
                ym->env_count = 0;
                if (!ym->env_hold && ++ym->env_step == 32) {
                    uint8_t shape = r[13];
                    ym->env_step = 0;
                    if (!(shape & 8)) {
                        ym->env_hold = 1;
                        ym->env_volume = 0;
                    } else {
                        if (shape & 1) ym->env_hold = 1;
                        if (shape & 2) ym->env_attack ^= 1;
                        if (shape & 1) ym->env_volume = ym->env_attack ? 31 : 0;
                    }
                }
                if (!ym->env_hold) ym->env_volume = ym->env_attack ? ym->env_step : (uint8_t)(31 - ym->env_step);
            }
        }
        for (unsigned c = 0; c < 3; ++c) {
            unsigned tone = ym->tone_level[c] | ((r[7] >> c) & 1u), noise = (ym->noise & 1u) | ((r[7] >> (c + 3)) & 1u);
            unsigned volume = r[8 + c] & 16 ? ym->env_volume : (r[8 + c] & 15) ? (r[8 + c] & 15u) * 2u + 1u : 0;
            if (tone && noise) sum += ym_level(volume);
        }
        ym->sum += sum;
        ++ym->sum_count;
        ym->sample_fraction += 32u * XXEMUL_AUDIO_SAMPLE_RATE;
        if (ym->sample_fraction >= ATARI_CLOCK) {
            int32_t value = (int32_t)(ym->sum / ym->sum_count), sample;
            ym->sample_fraction -= ATARI_CLOCK;
            ym->sum = 0;
            ym->sum_count = 0;
            ym->dc += ((value << 8) - ym->dc) >> 10;
            sample = clamp(value - (ym->dc >> 8), -32768, 32767);
            xxemul_audio_push(at->e, (int16_t)sample);
        }
    }
}

void atari_ym_write(xxemul_atari *at, unsigned reg, uint8_t value)
{
    atari_ym *ym = &at->h.ym;
    if (reg > 15) return;
    ym_run(at);
    ym->reg[reg] = value;
    if (reg == 13) {
        ym->env_step = ym->env_hold = 0;
        ym->env_count = 0;
        ym->env_attack = (value >> 2) & 1;
        ym->env_volume = ym->env_attack ? 0 : 31;
    }
}

/* --- floppy disks ---------------------------------------------------------- */

static int disk_geometry(atari_disk *disk)
{
    const uint8_t *b = disk->data;
    uint32_t sectors = disk->size / 512u, spt, sides;
    spt = b[0x18] | (b[0x19] << 8);
    sides = b[0x1a] | (b[0x1b] << 8);
    if (spt >= 8 && spt <= 36 && (sides == 1 || sides == 2) && !(sectors % (spt * sides)) && sectors / (spt * sides) <= 86) {
        disk->sectors = (uint16_t)spt;
        disk->sides = (uint16_t)sides;
        disk->tracks = (uint16_t)(sectors / (spt * sides));
        return 1;
    }
    for (sides = sectors > 500 * 2 ? 2 : 1; sides < 3; ++sides)
        for (spt = 9; spt <= 11; ++spt)
            if (!(sectors % (spt * sides)) && sectors / (spt * sides) >= 78 && sectors / (spt * sides) <= 86) {
                disk->sectors = (uint16_t)spt;
                disk->sides = (uint16_t)sides;
                disk->tracks = (uint16_t)(sectors / (spt * sides));
                return 1;
            }
    return 0;
}

int atari_disk_load(atari_disk *disk, const uint8_t *data, size_t size)
{
    memset(disk, 0, sizeof(*disk));
    if (size >= 10 && get16(data) == 0x0e0f) { /* MSA */
        uint32_t spt = get16(data + 2), sides = get16(data + 4) + 1u, first = get16(data + 6), last = get16(data + 8);
        uint32_t track = spt * 512u, total = (last + 1u) * sides;
        size_t pos = 10;
        if (!spt || spt > 36 || sides > 2 || last > 86 || first > last) return 0;
        disk->size = total * track;
        disk->data = calloc(1, disk->size);
        if (!disk->data) return 0;
        for (uint32_t t = first * sides; t < total; ++t) {
            uint32_t packed, out = 0;
            uint8_t *target = disk->data + t * track;
            if (size - pos < 2) goto bad;
            packed = get16(data + pos);
            pos += 2;
            if (packed > size - pos) goto bad;
            if (packed == track) memcpy(target, data + pos, track);
            else
                for (uint32_t i = 0; i < packed;) {
                    if (data[pos + i] != 0xe5) {
                        if (out == track) goto bad;
                        target[out++] = data[pos + i++];
                    } else {
                        uint32_t run;
                        if (packed - i < 4) goto bad;
                        run = get16(data + pos + i + 2);
                        if (run > track - out) goto bad;
                        memset(target + out, data[pos + i + 1], run);
                        out += run;
                        i += 4;
                    }
                }
            pos += packed;
        }
        disk->sectors = (uint16_t)spt;
        disk->sides = (uint16_t)sides;
        disk->tracks = (uint16_t)(last + 1);
        disk->msa = 1;
        return 1;
    bad:
        atari_disk_free(disk);
        return 0;
    }
    if (size < 80 * 9 * 512 - 9 * 512 || size > 86u * 2 * 36 * 512 || size % 512) return 0;
    disk->data = malloc(size);
    if (!disk->data) return 0;
    memcpy(disk->data, data, size);
    disk->size = (uint32_t)size;
    if (disk_geometry(disk)) return 1;
    atari_disk_free(disk);
    return 0;
}

int atari_disk_save(atari_disk *disk)
{
    xx_io_device *file;
    int ok;
    if (!disk->data || !disk->dirty || !disk->writable || disk->msa || !disk->path) return 1;
    file = xxemul_host_file_open(disk->path, "r+b");
    if (!file) return 0;
    ok = xx_io_write(file, disk->data, disk->size) == disk->size;
    ok = xx_io_close(file) == 0 && ok;
    if (ok) disk->dirty = 0;
    return ok;
}

void atari_disk_free(atari_disk *disk)
{
    (void)atari_disk_save(disk);
    free(disk->data);
    free(disk->path);
    memset(disk, 0, sizeof(*disk));
}

int atari_disk_sector(atari_disk *disk, unsigned track, unsigned side, unsigned sector, uint8_t **data)
{
    if (!disk->data || track >= disk->tracks || side >= disk->sides || !sector || sector > disk->sectors) return 0;
    *data = disk->data + ((track * disk->sides + side) * disk->sectors + sector - 1u) * 512u;
    return 1;
}

static void fdc_finish(xxemul_atari *at, uint64_t delay)
{
    at->h.fdc_event = at->h.clock + delay;
    at->h.fdc_status |= 1;
    schedule(at);
}

static atari_disk *fdc_drive(xxemul_atari *at)
{
    uint8_t port = at->h.ym.reg[14];
    return !(port & 2) ? &at->disk[0] : !(port & 4) ? &at->disk[1] : NULL;
}

/* Formatting: the sectors of a raw track, as far as the image has them. */
static void write_track(xxemul_atari *at, atari_disk *disk, unsigned side)
{
    atari_hardware *h = &at->h;
    const uint32_t size = h->dma_count * 512u < 6250u ? h->dma_count * 512u : 6250u;
    const uint8_t *raw = atari_memory(at, h->dma_address, size, 0);
    for (uint32_t i = 0; raw && i + 5 < size; ++i) {
        uint32_t mark = i + 5;
        uint8_t *data;
        if (raw[i] != 0xfe || raw[i + 1] != disk->head || raw[i + 4] != 2) continue;
        while (mark < size && mark < i + 64 && raw[mark] != 0xfb) ++mark;
        if (mark + 512 >= size || raw[mark] != 0xfb || !atari_disk_sector(disk, raw[i + 1], side, raw[i + 3], &data)) continue;
        memcpy(data, raw + mark + 1, 512);
        disk->dirty = 1;
        i = mark + 512;
    }
    h->dma_address = (h->dma_address + size / 512u * 512u) & 0xffffffu;
    h->dma_count = (uint16_t)(h->dma_count - size / 512u);
}

/* The time of the current command has passed. */
static void fdc_done(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    const uint8_t command = h->fdc_command;
    atari_disk *disk = fdc_drive(at);
    h->fdc_event = ATARI_NEVER;
    if (command == 0xd4) { /* an interrupt at every index pulse */
        h->fdc_event = h->clock + ATARI_CLOCK / 5;
        mfp_line(at, 5, 0);
        return;
    }
    if ((command & 0xf0) == 0xf0 && !(h->fdc_status & 0x50)) write_track(at, disk, (h->ym.reg[14] & 1) ? 0 : 1);
    if ((command & 0xc0) == 0x80 && !(h->fdc_status & 0x50)) {
        int writing = command & 0x20;
        uint8_t *data, *memory;
        if (!disk || !disk->data || disk->head != h->fdc_track || !atari_disk_sector(disk, h->fdc_track, (h->ym.reg[14] & 1) ? 0 : 1, h->fdc_sector, &data)) h->fdc_status |= 0x10;
        else if (!h->dma_count) h->fdc_status |= 0x04;
        else {
            memory = atari_memory(at, h->dma_address, 512, !writing);
            if (memory) {
                if (writing) {
                    memcpy(data, memory, 512);
                    disk->dirty = 1;
                } else memcpy(memory, data, 512);
            }
            h->dma_address = (h->dma_address + 512u) & 0xffffffu;
            --h->dma_count;
            if (command & 0x10) {
                ++h->fdc_sector;
                if (h->dma_count) { /* the next sector; the last one of a track ends in "not found" */
                    fdc_finish(at, (at->tos ? 1u : 8u) * 22000u);
                    return;
                }
            }
        }
    }
    h->fdc_status &= 0xfeu;
    h->fdc_motor = h->clock + ATARI_CLOCK * 9ull / 5; /* it runs on for nine turns */
    mfp_line(at, 5, 0);
}

static void fdc_command(xxemul_atari *at, uint8_t command)
{
    atari_hardware *h = &at->h;
    atari_disk *disk = fdc_drive(at);
    unsigned side = (h->ym.reg[14] & 1) ? 0 : 1;
    mfp_line(at, 5, 1);
    if ((command & 0xf0) == 0xd0) { /* force interrupt */
        h->fdc_event = ATARI_NEVER;
        h->fdc_status &= 0xfeu;
        h->fdc_type1 = 1;
        h->fdc_motor = h->clock + ATARI_CLOCK * 9ull / 5;
        h->fdc_command = command;
        if (command == 0xd4) h->fdc_event = h->clock + ATARI_CLOCK / 5 - h->clock % (ATARI_CLOCK / 5);
        else if (command & 8) mfp_line(at, 5, 0);
        schedule(at);
        return;
    }
    h->fdc_command = command;
    h->fdc_status = 0x80;
    if (!(command & 0x80)) {
        unsigned steps = 1;
        int head = disk ? disk->head : 0;
        h->fdc_type1 = 1;
        switch (command >> 4) {
            case 0:
                steps = (unsigned)head;
                head = 0;
                h->fdc_track = 0;
                break;
            case 1:
                steps = (unsigned)abs((int)h->fdc_data - (int)h->fdc_track);
                head = clamp(head + (int)h->fdc_data - (int)h->fdc_track, 0, 85);
                h->fdc_track = h->fdc_data;
                break;
            default: {
                int direction;
                if (command & 0x40) h->fdc_step = !(command & 0x20);
                direction = h->fdc_step ? 1 : -1;
                head = clamp(head + direction, 0, 85);
                if (command & 0x10) h->fdc_track = (uint8_t)(h->fdc_track + direction);
                break;
            }
        }
        if (disk) disk->head = (uint8_t)head;
        fdc_finish(at, 2000u + steps * 24000u);
        return;
    }
    h->fdc_type1 = 0;
    if (!disk || !disk->data) {
        h->fdc_status |= 0x10;
        fdc_finish(at, ATARI_CLOCK / 10); /* a real drive would never answer */
        return;
    }
    if (command < 0xc0) { /* sectors: they arrive one by one */
        if (command & 0x20 && !disk->writable) {
            h->fdc_status |= 0x40;
            fdc_finish(at, 2000);
            return;
        }
        fdc_finish(at, (at->tos ? 1u : 8u) * 5000u + (at->tos ? 1u : 8u) * 16384u);
        return;
    }
    if (command < 0xe0) { /* read address */
        uint8_t id[6] = {disk->head, (uint8_t)side, 1, 2, 0, 0};
        uint8_t *memory = atari_memory(at, h->dma_address, 6, 1);
        id[2] = (uint8_t)(1 + h->clock / 20000 % disk->sectors);
        if (side >= disk->sides || disk->head >= disk->tracks) h->fdc_status |= 0x10;
        else {
            if (memory) memcpy(memory, id, 6);
            h->fdc_sector = disk->head;
        }
        fdc_finish(at, 20000);
        return;
    }
    /* read or write a track */
    if (!(command & 0x10)) h->fdc_status |= 0x10; /* the image has no raw track to read */
    else if (!disk->writable) h->fdc_status |= 0x40;
    fdc_finish(at, ATARI_CLOCK / 5);
}

static uint16_t dma_read(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    if (h->dma_mode & 0x10) return h->dma_count;
    if (h->dma_mode & 8) return 0xff; /* no hard disk */
    switch ((h->dma_mode >> 1) & 3) {
        case 0: {
            uint8_t status = (uint8_t)(h->fdc_status | 0x80);
            if (h->fdc_event == ATARI_NEVER && h->clock >= h->fdc_motor) status &= 0x7f;
            const atari_disk *disk = fdc_drive(at);
            if (h->fdc_type1) {
                status &= 0x81;
                status |= 0x20;
                if (disk && !disk->head) status |= 4;
                if (disk && disk->data && h->clock % (ATARI_CLOCK / 5) < 30000) status |= 2;
                if (disk && (!disk->data || !disk->writable)) status |= 0x40;
                if (disk && disk->changed > h->clock) status ^= 0x40;
            }
            mfp_line(at, 5, 1);
            return status;
        }
        case 1: return h->fdc_track;
        case 2: return h->fdc_sector;
        default: return h->fdc_data;
    }
}

static void dma_write(xxemul_atari *at, uint16_t value)
{
    atari_hardware *h = &at->h;
    if (h->dma_mode & 0x10) {
        h->dma_count = value & 0xff;
        return;
    }
    if (h->dma_mode & 8) return;
    switch ((h->dma_mode >> 1) & 3) {
        case 0: fdc_command(at, (uint8_t)value); break;
        case 1: h->fdc_track = (uint8_t)value; break;
        case 2: h->fdc_sector = (uint8_t)value; break;
        default: h->fdc_data = (uint8_t)value; break;
    }
}

/* --- video ------------------------------------------------------------------ */

static unsigned line_cycles(const xxemul_atari *at) { return at->h.mono ? 224u : at->h.sync & 2 ? 512u : 508u; }
static unsigned frame_lines(const xxemul_atari *at) { return at->h.mono ? 501u : at->h.sync & 2 ? 313u : 263u; }
static unsigned first_line(const xxemul_atari *at) { return at->h.mono ? 36u : at->h.sync & 2 ? 63u : 34u; }
static unsigned display_lines(const xxemul_atari *at) { return at->h.mono ? 400u : 200u; }
static unsigned display_start(const xxemul_atari *at) { return at->h.mono ? 4u : 56u; }
static unsigned display_end(const xxemul_atari *at) { return at->h.mono ? 164u : 376u; }

static uint32_t color(uint16_t value)
{
    uint32_t r = (value >> 8) & 7u, g = (value >> 4) & 7u, b = value & 7u;
    return 0xff000000u | (r * 255u / 7u) << 16 | (g * 255u / 7u) << 8 | b * 255u / 7u;
}

/* The clock after the current instruction, as far as it has run. The video chip
 * owns every other pair of cycles, so the bus is free at multiples of four. */
static uint64_t instruction_clock(const xxemul_atari *at)
{
    uint64_t start = (at->h.clock + at->e->m68k_lead_cycles + 3u) & ~(uint64_t)3;
    return start + at->h.bus_words * 4u + at->e->m68k_extra_cycles - at->e->m68k_lead_cycles;
}

static uint32_t video_position(const xxemul_atari *at)
{
    const atari_hardware *h = &at->h;
    uint32_t line_size = h->mono ? 80u : 160u;
    uint64_t start = h->line_event - (h->line_phase ? line_cycles(at) : display_end(at));
    uint64_t now = instruction_clock(at);
    unsigned cycle = (unsigned)(now > start ? now - start : 0);
    if (h->line < first_line(at) || h->line >= first_line(at) + display_lines(at) || h->line_phase || cycle < display_start(at)) return h->video_counter;
    cycle = (cycle - display_start(at)) / 2u & ~1u;
    return h->video_counter + (cycle < line_size ? cycle : line_size);
}

static void render_line(xxemul_atari *at, unsigned y)
{
    atari_hardware *h = &at->h;
    uint32_t size = h->mono ? 80u : 160u, colors[16];
    const uint8_t *p = atari_memory(at, h->video_counter, size, 0);
    uint32_t *out = at->pixels + y * 640u;
    h->video_counter = (h->video_counter + size) & 0xffffffu;
    if (!p) {
        for (unsigned x = 0; x < 640; ++x) out[x] = 0xff000000u;
        return;
    }
    if (h->mono) {
        uint32_t ink = h->palette[0] & 1 ? 0xff000000u : 0xffffffffu;
        for (unsigned x = 0; x < 640; ++x) out[x] = p[x >> 3] & (0x80u >> (x & 7)) ? ink : ink ^ 0xffffffu;
        return;
    }
    for (unsigned i = 0; i < 16; ++i) colors[i] = color(h->palette[i]);
    if ((h->resolution & 3) == 1) {
        at->line_seen[1] = 1;
        for (unsigned x = 0; x < 640; x += 16, p += 4) {
            uint32_t a = get16(p), b = get16(p + 2);
            for (unsigned i = 0; i < 16; ++i, a <<= 1, b <<= 1) out[x + i] = colors[((a >> 15) & 1u) | ((b >> 14) & 2u)];
        }
        return;
    }
    at->line_seen[0] = 1;
    for (unsigned x = 0; x < 640; x += 32, p += 8) {
        uint32_t a = get16(p), b = get16(p + 2), c = get16(p + 4), d = get16(p + 6);
        for (unsigned i = 0; i < 32; i += 2, a <<= 1, b <<= 1, c <<= 1, d <<= 1)
            out[x + i] = out[x + i + 1] = colors[((a >> 15) & 1u) | ((b >> 14) & 2u) | ((c >> 13) & 4u) | ((d >> 12) & 8u)];
    }
}

static void frame_done(xxemul_atari *at)
{
    unsigned lines = display_lines(at), low = !at->h.mono && !at->line_seen[1];
    at->frame_width = low ? 320 : 640;
    at->frame_height = lines;
    if (low)
        for (unsigned i = 0; i < lines * 320u; ++i) at->frame[i] = at->pixels[i / 320u * 640u + i % 320u * 2u];
    else memcpy(at->frame, at->pixels, lines * 640u * sizeof(uint32_t));
    at->line_seen[0] = at->line_seen[1] = 0;
    ++at->h.frames;
}

static void take_console_keys(xxemul_atari *at)
{
    xxemul *e = at->e;
    const size_t capacity = sizeof(e->key_queue) / sizeof(e->key_queue[0]);
    while (e->key_count && at->h.fifo_count < 64) {
        uint16_t key = e->key_queue[e->key_head];
        if (!atari_type_character(at, (uint8_t)key, (uint8_t)(key >> 8))) break;
        e->key_head = (uint8_t)((e->key_head + 1u) % capacity);
        --e->key_count;
    }
}

static void line_event(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    if (!h->line_phase) {
        if (h->line >= first_line(at) && h->line < first_line(at) + display_lines(at)) {
            render_line(at, h->line - first_line(at));
            if (h->line == first_line(at) + display_lines(at) - 1u) frame_done(at);
            if (!(h->aer & 8)) timer_event(at, 1);
        }
        h->line_phase = 1;
        h->line_event += line_cycles(at) - display_end(at);
        return;
    }
    h->line_phase = 0;
    h->display_event = h->line_event + display_start(at);
    h->line_event += display_end(at);
    h->hbl_pending = 1;
    if (++h->line >= frame_lines(at)) {
        h->line = 0;
        h->vbl_pending = 1;
        h->video_counter = h->video_base;
        ym_run(at);
        take_console_keys(at);
        if (h->mouse_mode == 1 && h->fifo_count < 32) mouse_flush(at, 0);
    }
    /* Timer B may count the starts of the picture lines instead of their ends. */
    if (!(h->aer & 8) || h->timer[1].control != 8 || h->line < first_line(at) || h->line >= first_line(at) + display_lines(at)) h->display_event = ATARI_NEVER;
    update_interrupts(at);
}

/* --- clock -------------------------------------------------------------------- */

static void schedule(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    uint64_t next = h->line_event;
    if (h->kbd_event < next) next = h->kbd_event;
    if (h->fdc_event < next) next = h->fdc_event;
    if (h->display_event < next) next = h->display_event;
    for (unsigned i = 0; i < 4; ++i)
        if (h->timer[i].expiry != ATARI_NEVER && ((h->timer[i].expiry + 255u) >> 8) < next) next = (h->timer[i].expiry + 255u) >> 8;
    h->next_event = next;
}

static void run_events(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    const uint64_t now = h->clock;
    while (h->next_event <= now) {
        h->clock = h->next_event; /* each event sees its own time */
        for (unsigned i = 0; i < 4; ++i) {
            atari_timer *t = &h->timer[i];
            if (t->expiry != ATARI_NEVER && t->expiry <= h->clock << 8) {
                t->expiry += t->period;
                mfp_request(at, timer_channel[i]);
            }
        }
        if (h->display_event <= h->clock) {
            h->display_event = ATARI_NEVER;
            timer_event(at, 1);
        }
        if (h->line_event <= h->clock) line_event(at);
        if (h->kbd_event <= h->clock) keyboard_event(at);
        if (h->fdc_event <= h->clock) fdc_done(at);
        schedule(at);
    }
    h->clock = now;
}

void atari_run_until(xxemul_atari *at, uint64_t clock)
{
    if (clock > at->h.clock) at->h.clock = clock;
    if (at->h.next_event <= at->h.clock) run_events(at);
}

static xxemul_status accept_interrupt(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    unsigned level = h->irq_level, vector;
    if (level == 6) {
        int channel = mfp_channel(at);
        vector = (h->vr & 0xf0u) | (unsigned)channel;
        h->ipr &= (uint16_t)~(1u << channel);
        if (h->vr & 8) h->isr |= (uint16_t)(1u << channel);
    } else if (level == 4) {
        vector = 28;
        h->vbl_pending = 0;
    } else {
        vector = 26;
        h->hbl_pending = 0;
    }
    update_interrupts(at);
    h->stopped = 0;
    h->clock = (h->clock + 59u) & ~(uint64_t)3; /* 44, and the wait of the acknowledge cycle */
    return xxemul_m68k_interrupt(at->e, level, vector);
}

xxemul_status xxemul_atari_step(xxemul *e, xxemul_step_info *info)
{
    xxemul_atari *at = e->atari;
    atari_hardware *h = &at->h;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (at->exit_code >= 0 || at->terminal != XXEMUL_STATUS_OK) {
        e->halted = 1;
        return at->terminal != XXEMUL_STATUS_OK ? at->terminal : XXEMUL_STATUS_HALTED;
    }
    if (h->irq_level > ((e->m68k.sr >> 8) & 7u)) {
        status = accept_interrupt(at);
        if (status != XXEMUL_STATUS_OK) {
            atari_fail(at, status, "Atari ST: an interrupt could not enter its handler");
            return status;
        }
    }
    if (h->stopped) {
        uint64_t limit = h->clock + ATARI_CLOCK / 50;
        if (info) {
            memset(info, 0, sizeof(*info));
            info->address = info->next_address = e->m68k.pc;
        }
        do atari_run_until(at, h->next_event);
        while (h->irq_level <= ((e->m68k.sr >> 8) & 7u) && h->clock < limit);
    } else {
        h->bus_words = 0;
        at->waiting = 0;
        status = xxemul_m68k_step(e, info);
        h->clock = instruction_clock(at);
        if (h->next_event <= h->clock) run_events(at);
        if (at->waiting) { /* nothing happens before the next event; at most a frame passes */
            uint64_t limit = h->clock + ATARI_CLOCK / 50;
            while (h->irq_level <= ((e->m68k.sr >> 8) & 7u) && h->clock < limit) atari_run_until(at, h->next_event);
            if (at->waiting == 1 && !e->key_count && atari_ikbd_idle(at) && at->exit_code < 0 && at->terminal == XXEMUL_STATUS_OK) return XXEMUL_STATUS_INPUT_REQUIRED;
        }
    }
    if (at->exit_code >= 0 || at->terminal != XXEMUL_STATUS_OK) {
        atari_run_until(at, h->clock + ATARI_CLOCK / 25); /* the last output gets to the screen */
        e->halted = 1;
        return at->terminal != XXEMUL_STATUS_OK ? at->terminal : XXEMUL_STATUS_HALTED;
    }
    return status;
}

void xxemul_atari_stop(xxemul *e)
{
    e->atari->h.stopped = 1;
}

/* --- bus ------------------------------------------------------------------------ */

uint8_t *atari_memory(xxemul_atari *at, uint32_t address, uint32_t size, int writing)
{
    address &= 0xffffffu;
    if (address <= at->h.ram_size && size <= at->h.ram_size - address) return at->e->region_data + address;
    if (!writing && at->rom && address >= at->rom_base && address - at->rom_base <= at->rom_size && size <= at->rom_size - (address - at->rom_base))
        return at->rom + (address - at->rom_base);
    return NULL;
}

uint32_t atari_peek(xxemul_atari *at, uint32_t address, unsigned size)
{
    const uint8_t *p = atari_memory(at, address, size, 0);
    uint32_t value = 0;
    if (p)
        while (size--) value = (value << 8) | *p++;
    return value;
}

void atari_poke(xxemul_atari *at, uint32_t address, unsigned size, uint32_t value)
{
    uint8_t *p = atari_memory(at, address, size, 1);
    if (p)
        while (size--) *p++ = (uint8_t)(value >> (8 * size));
}

void atari_fail(xxemul_atari *at, xxemul_status status, const char *message)
{
    if (at->terminal != XXEMUL_STATUS_OK) return;
    at->terminal = status;
    snprintf(at->error, sizeof(at->error), "%s", message);
}

static int bus_io_read(xxemul_atari *at, uint32_t a, uint8_t *value)
{
    atari_hardware *h = &at->h;
    *value = 0xff;
    switch (a >> 8) {
        case 0xff80:
            if (a >= 0xff8010) return 0;
            if (a == 0xff8001) *value = h->memctrl;
            return 1;
        case 0xff82: {
            uint32_t position;
            if (a >= 0xff8280 || (a >= 0xff8210 && a < 0xff8240)) return 0;
            switch (a) {
                case 0xff8201: *value = (uint8_t)(h->video_base >> 16); break;
                case 0xff8203: *value = (uint8_t)(h->video_base >> 8); break;
                case 0xff8205: case 0xff8207: case 0xff8209:
                    position = video_position(at);
                    *value = (uint8_t)(position >> (a == 0xff8205 ? 16 : a == 0xff8207 ? 8 : 0));
                    break;
                case 0xff820a: *value = h->sync | 0xfcu; break;
                case 0xff8260: *value = h->resolution | 0xfcu; break;
                default:
                    if (a >= 0xff8240 && a < 0xff8260) {
                        uint16_t entry = h->palette[(a >> 1) & 15];
                        *value = (uint8_t)(a & 1 ? entry : entry >> 8);
                    }
                    break;
            }
            return 1;
        }
        case 0xff86:
            if (a >= 0xff8610) return 0;
            if (a == 0xff8605) *value = (uint8_t)dma_read(at);
            else if (a == 0xff8607) *value = (uint8_t)(1u | (h->dma_count ? 2u : 0u));
            else if (a == 0xff8609) *value = (uint8_t)(h->dma_address >> 16);
            else if (a == 0xff860b) *value = (uint8_t)(h->dma_address >> 8);
            else if (a == 0xff860d) *value = (uint8_t)h->dma_address;
            else if (a == 0xff8604 || a == 0xff8606) *value = 0;
            return 1;
        case 0xff88:
            if (!(a & 3)) *value = h->ym.select < 16 ? h->ym.reg[h->ym.select] : 0xff;
            return 1;
        case 0xfffa:
            if (a >= 0xfffa40) return 0;
            if (a & 1) *value = mfp_read(at, (a & 63) >> 1);
            return 1;
        case 0xfffc:
            if (a == 0xfffc00) {
                *value = (uint8_t)(2u | h->kbd_full);
                if ((h->kbd_full && h->kbd_control & 0x80) || (h->kbd_control & 0x60) == 0x20) *value |= 0x80;
            } else if (a == 0xfffc02) {
                *value = h->kbd_data;
                if (h->kbd_full) {
                    h->kbd_full = 0;
                    acia_update(at);
                }
            } else if (a == 0xfffc04) *value = (uint8_t)(2u | ((h->midi_control & 0x60) == 0x20 ? 0x80 : 0));
            else if (a == 0xfffc06) *value = 0;
            return 1;
        case 0xfffd: return 1;
        default: return 0;
    }
}

static int bus_io_write(xxemul_atari *at, uint32_t a, uint8_t value)
{
    atari_hardware *h = &at->h;
    switch (a >> 8) {
        case 0xff80:
            if (a >= 0xff8010) return 0;
            if (a == 0xff8001) h->memctrl = value;
            return 1;
        case 0xff82:
            if (a >= 0xff8280 || (a >= 0xff8210 && a < 0xff8240)) return 0;
            if (a == 0xff8201) h->video_base = (h->video_base & 0xff00u) | ((uint32_t)(value & 0x3f) << 16);
            else if (a == 0xff8203) h->video_base = (h->video_base & 0xff0000u) | ((uint32_t)value << 8);
            else if (a == 0xff820a) h->sync = value & 3;
            else if (a == 0xff8260) h->resolution = value & 3;
            else if (a >= 0xff8240 && a < 0xff8260) {
                uint16_t *entry = &h->palette[(a >> 1) & 15];
                *entry = (uint16_t)(a & 1 ? (*entry & 0x700u) | (value & 0x77u) : (*entry & 0x77u) | ((value & 7u) << 8));
            }
            return 1;
        case 0xff86:
            if (a >= 0xff8610) return 0;
            if (a == 0xff8609) h->dma_address = (h->dma_address & 0xffffu) | ((uint32_t)(value & 0x3f) << 16);
            else if (a == 0xff860b) h->dma_address = (h->dma_address & 0xff00ffu) | ((uint32_t)value << 8);
            else if (a == 0xff860d) h->dma_address = (h->dma_address & 0xffff00u) | value;
            return 1;
        case 0xff88:
            if (!(a & 3)) h->ym.select = value;
            else if ((a & 3) == 2) atari_ym_write(at, h->ym.select, value);
            return 1;
        case 0xfffa:
            if (a >= 0xfffa40) return 0;
            if (a & 1) mfp_write(at, (a & 63) >> 1, value);
            return 1;
        case 0xfffc:
            if (a == 0xfffc00) {
                h->kbd_control = value;
                if ((value & 3) == 3) h->kbd_full = 0;
                acia_update(at);
            } else if (a == 0xfffc02) atari_ikbd_write(at, value);
            else if (a == 0xfffc04) {
                h->midi_control = value;
                acia_update(at);
            }
            return 1;
        case 0xfffd: return 1;
        default: return 0;
    }
}

/* The MFP and the ACIAs keep the processor waiting. */
static void slow_access(xxemul *e, uint32_t a)
{
    if (a >= 0xfffa00 && a < 0xfffc08) e->m68k_extra_cycles += a < 0xfffc00 ? 4u : 8u;
}

int xxemul_atari_read(xxemul *e, uint32_t address, unsigned size, uint32_t *value)
{
    xxemul_atari *at = e->atari;
    uint32_t a = address & 0xffffffu, result = 0;
    at->h.bus_words += size == 4 ? 2u : 1u;
    if (a + size <= at->h.ram_size && (a >= 0x800 || e->m68k.sr & 0x2000)) {
        const uint8_t *p = a < 8 && at->rom ? at->rom + a : e->region_data + a;
        *value = size == 1 ? *p : size == 2 ? get16(p) : get32(p);
        return 1;
    }
    if (at->rom && a >= at->rom_base && a + size <= at->rom_base + at->rom_size) {
        const uint8_t *p = at->rom + (a - at->rom_base);
        *value = size == 1 ? *p : size == 2 ? get16(p) : get32(p);
        return 1;
    }
    if (!at->rom && a >= 0xfc0000 && a + size <= 0xff0000) { /* programs look for the version of TOS here */
        const uint8_t *p = e->region_data + TOS_HEADER + (a - 0xfc0000);
        *value = a - 0xfc0000 + size > 48 ? 0 : size == 1 ? *p : size == 2 ? get16(p) : get32(p);
        return 1;
    }
    if ((a >= at->h.ram_size && a < 0x400000) || (a >= 0xfa0000 && a < 0xfc0000)) { /* unused memory bank; no cartridge */
        *value = UINT32_MAX >> (32u - 8u * size);
        return 1;
    }
    if (a < 0xff8000 || !(e->m68k.sr & 0x2000)) return 0;
    if (size > 1 && a >= 0xff8604 && a < 0xff8608) { /* 16-bit registers */
        uint32_t end = a + size;
        for (; a < end; a += 2) {
            uint16_t word = a < 0xff8606 ? dma_read(at) : a < 0xff8608 ? (uint16_t)(1u | (at->h.dma_count ? 2u : 0u)) : (uint16_t)(0xff00u | (at->h.dma_address >> 16));
            result = (result << 16) | word;
        }
        *value = result;
        return 1;
    }
    slow_access(e, a);
    for (unsigned i = 0; i < size; ++i) {
        uint8_t byte;
        if (!bus_io_read(at, a + i, &byte)) return 0;
        result = (result << 8) | byte;
    }
    *value = result;
    return 1;
}

int xxemul_atari_write(xxemul *e, uint32_t address, unsigned size, uint32_t value)
{
    xxemul_atari *at = e->atari;
    uint32_t a = address & 0xffffffu;
    at->h.bus_words += size == 4 ? 2u : 1u;
    if (a + size <= at->h.ram_size && (a >= 0x800 || e->m68k.sr & 0x2000)) {
        uint8_t *p = e->region_data + a;
        if (a < 8) return 0;
        if (size == 1) *p = (uint8_t)value;
        else if (size == 2) put16(p, value);
        else put32(p, value);
        return 1;
    }
    if (a >= at->h.ram_size && a < 0x400000) return 1;
    if (a < 0xff8000 || !(e->m68k.sr & 0x2000)) return 0;
    if (size > 1 && a >= 0xff8604 && a < 0xff8608) {
        for (const uint32_t end = a + size; a < end; a += 2) {
            const uint16_t word = (uint16_t)(end - a > 2 ? value >> 16 : value);
            if (a == 0xff8604) dma_write(at, word);
            else if (a == 0xff8606) {
                if ((at->h.dma_mode ^ word) & 0x100) at->h.dma_count = 0; /* a new direction clears the DMA */
                at->h.dma_mode = word;
            } else (void)bus_io_write(at, a + 1, (uint8_t)word);
        }
        return 1;
    }
    slow_access(e, a);
    for (unsigned i = 0; i < size; ++i)
        if (!bus_io_write(at, a + i, (uint8_t)(value >> (8u * (size - 1u - i))))) return 0;
    return 1;
}

const uint8_t *xxemul_atari_code(xxemul *e, uint32_t address, size_t *available)
{
    xxemul_atari *at = e->atari;
    uint32_t a = address & 0xffffffu;
    if (a < at->h.ram_size) {
        *available = at->h.ram_size - a;
        return e->region_data + a;
    }
    if (at->rom && a >= at->rom_base && a - at->rom_base < at->rom_size) {
        *available = at->rom_size - (a - at->rom_base);
        return at->rom + (a - at->rom_base);
    }
    return NULL;
}

void atari_reset(xxemul_atari *at)
{
    atari_hardware *h = &at->h;
    uint32_t ram = h->ram_size;
    uint8_t mono = h->mono;
    memset(h, 0, sizeof(*h));
    h->ram_size = ram;
    h->mono = mono;
    h->resolution = mono ? 2 : 0;
    h->sync = 2;
    h->gpip_in = (uint8_t)(mono ? 0x7e : 0xfe);
    h->kbd_event = h->fdc_event = h->display_event = ATARI_NEVER;
    for (unsigned i = 0; i < 4; ++i) h->timer[i].expiry = ATARI_NEVER;
    h->mouse_mode = h->joystick_mode = 1;
    h->threshold_x = h->threshold_y = 1;
    h->limit_x = 319;
    h->limit_y = 199;
    h->ym.reg[7] = 0xff;
    h->ym.reg[14] = 0xff;
    h->ym.noise = 1;
    h->ym.env_hold = 1;
    h->fdc_type1 = 1;
    h->line_event = display_end(at);
    schedule(at);
}

/* --- host devices ------------------------------------------------------------------ */

static uint8_t scan_from_hid(uint16_t key)
{
    static const uint8_t scans[] = {
        0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, /* A-M */
        0x31, 0x18, 0x19, 0x10, 0x13, 0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c, /* N-Z */
        0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x1c, 0x01, 0x0e, 0x0f, 0x39, 0x0c, 0x0d, 0x1a, 0x1b, 0x2b, 0x2b, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3a,
        0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x62, 0x61,       /* F1-F12: F11 Help, F12 Undo */
        0, 0, 0, 0x52, 0x47, 0x62, 0x53, 0, 0x61, 0x4d, 0x4b, 0x50, 0x48,             /* page keys: Help, Undo */
        0, 0x65, 0x66, 0x4a, 0x4e, 0x72, 0x6d, 0x6e, 0x6f, 0x6a, 0x6b, 0x6c, 0x67, 0x68, 0x69, 0x70, 0x71, 0x60};
    static const uint8_t modifiers[8] = {0x1d, 0x2a, 0x38, 0, 0x1d, 0x36, 0x38, 0};
    if (key >= 4 && key < 4 + sizeof(scans)) return scans[key - 4];
    if (key >= 0xe0 && key <= 0xe7) return modifiers[key - 0xe0];
    return 0;
}

/* The keypad without Num Lock, and right Ctrl, are the joystick in port 1. */
static int keypad_joystick(xxemul_atari *at, const xxemul_input_event *event)
{
    static const uint8_t keypad[10] = {2 | 4, 2, 2 | 8, 4, 0x80, 8, 1 | 4, 1, 1 | 8, 0x80};
    uint8_t mask, state = at->h.joystick[1];
    if (event->key == 0xe4) mask = 0x80;
    else if (event->key >= 0x59 && event->key <= 0x62 && !(event->modifiers & XXEMUL_MOD_NUM_LOCK)) mask = keypad[event->key - 0x59];
    else return 0;
    atari_ikbd_joystick(at, 1, (uint8_t)(event->pressed ? state | mask : state & ~mask));
    return 1;
}

xxemul_status xxemul_atari_device_input(xxemul *e, const xxemul_input_event *event)
{
    xxemul_atari *at;
    atari_hardware *h;
    if (!e || !event || e->in_step || !e->atari) return XXEMUL_STATUS_INVALID_ARGUMENT;
    at = e->atari;
    h = &at->h;
    switch (event->type) {
        case XXEMUL_INPUT_KEY:
            if (event->repeat || keypad_joystick(at, event)) break; /* the guest repeats keys itself */
            atari_ikbd_key(at, scan_from_hid(event->key), event->pressed);
            break;
        case XXEMUL_INPUT_POINTER_RELATIVE: atari_ikbd_mouse(at, event->x, event->y); break;
        case XXEMUL_INPUT_POINTER_BUTTON:
            if (event->button == 1 || event->button == 2) {
                uint8_t mask = event->button;
                atari_ikbd_buttons(at, (uint8_t)(event->pressed ? h->buttons | mask : h->buttons & ~mask));
            }
            break;
        case XXEMUL_INPUT_JOYSTICK_AXIS: {
            uint8_t low = event->button & 1 ? 1 : 4, high = event->button & 1 ? 2 : 8, state = h->joystick[1];
            if (event->button > 1) break;
            state &= (uint8_t)~(low | high);
            if (event->x < -12000) state |= low;
            if (event->x > 12000) state |= high;
            atari_ikbd_joystick(at, 1, state);
            break;
        }
        case XXEMUL_INPUT_JOYSTICK_BUTTON:
            atari_ikbd_joystick(at, 1, (uint8_t)(event->pressed ? h->joystick[1] | 0x80 : h->joystick[1] & 0x7f));
            break;
        case XXEMUL_INPUT_RESET:
            for (unsigned scan = 1; scan < 128; ++scan) atari_ikbd_key(at, (uint8_t)scan, 0);
            atari_ikbd_buttons(at, 0);
            atari_ikbd_joystick(at, 1, 0);
            break;
        default: break;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_atari_publish_video(xxemul *e, xxemul_devices *devices)
{
    xxemul_video_frame frame;
    if (!e || !devices || !e->atari || e->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!e->atari->frame_width) { /* before the first picture the screen is blank */
        e->atari->frame_width = 320;
        e->atari->frame_height = 200;
        for (unsigned i = 0; i < 320u * 200u; ++i) e->atari->frame[i] = 0xffffffffu;
    }
    memset(&frame, 0, sizeof(frame));
    frame.format = XXEMUL_VIDEO_ARGB32;
    frame.width = e->atari->frame_width;
    frame.height = e->atari->frame_height;
    frame.stride = frame.width * sizeof(uint32_t);
    if (frame.width == 640 && frame.height == 200) {
        frame.aspect_width = 8;
        frame.aspect_height = 5;
    }
    frame.pixels = e->atari->frame;
    return xxemul_devices_publish_frame(devices, &frame);
}

uint64_t xxemul_atari_clock(const xxemul *e)
{
    return e && e->atari ? e->atari->h.clock : 0;
}
