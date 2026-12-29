/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The Atari ST machine: shared by the hardware and the built-in TOS. */
#ifndef XXEMUL_ATARIST_MACHINE_H
#define XXEMUL_ATARIST_MACHINE_H

#include "xxemul_atarist.h"
#include "../xxemul_host_path.h"
#include "../xxemul_fat.h"

#include <stdlib.h>
#include <string.h>

enum {
    ATARI_CLOCK = 8021247,    /* CPU cycles in a second (PAL) */
    ATARI_MFP_CLOCK = 2457600,
    ATARI_IKBD_BYTE = 10267,  /* CPU cycles of a byte at 7812.5 baud */
    ATARI_IKBD_FIFO = 1024,
    ATARI_LINES = 400,
    ATARI_CALL = 0xfa00       /* line F opcodes that enter the built-in TOS */
};
#define ATARI_NEVER UINT64_MAX

/* MFP channels: the bit numbers of IERA:IERB. */
enum {
    MFP_BUSY, MFP_DCD, MFP_CTS, MFP_BLITTER, MFP_TIMER_D, MFP_TIMER_C, MFP_ACIA, MFP_DISK,
    MFP_TIMER_B, MFP_TX_ERROR, MFP_TX_EMPTY, MFP_RX_ERROR, MFP_RX_FULL, MFP_TIMER_A, MFP_RING, MFP_MONO
};

typedef struct atari_timer {
    uint64_t expiry;  /* CPU clock * 256, or ATARI_NEVER */
    uint64_t period;  /* CPU clock * 256 */
    uint8_t control;  /* 0 stopped, 1-7 delay mode, 8 event count */
    uint8_t reload, count;
} atari_timer;

typedef struct atari_ym {
    uint8_t reg[16], select;
    uint32_t tone_count[3], noise_count, env_count, noise;
    uint8_t tone_level[3], env_step, env_hold, env_attack, env_volume, noise_divider;
    uint64_t clock;           /* CPU clock up to which it has run */
    uint32_t sample_fraction;
    int64_t sum;
    uint32_t sum_count;
    int32_t dc;
} atari_ym;

typedef struct atari_disk {
    uint8_t *data;
    uint32_t size;
    uint16_t sectors, sides, tracks;
    uint8_t writable, dirty, msa;
    char *path;
    uint8_t head;             /* the track under the head */
    uint64_t changed;         /* reads as write-protected until this clock */
} atari_disk;

/* Everything here is plain data, so that a saved state can copy it. */
typedef struct atari_hardware {
    uint64_t clock, next_event;
    uint32_t speed, clock_part; /* a processor of so many times 8 MHz, and its cycles that are not a whole one of the clock yet */
    uint32_t bus_words;
    uint8_t stopped, irq_level;
    uint32_t ram_size;

    /* video */
    uint64_t frame_start, line_event, display_event;
    uint32_t line;            /* of the frame */
    uint8_t line_phase;       /* 0: display end next, 1: line end next */
    uint8_t mono;             /* the monitor */
    uint8_t memctrl, sync, resolution;
    uint16_t palette[16];
    uint32_t video_base, video_counter;
    uint8_t vbl_pending, hbl_pending;
    uint64_t frames;

    /* MFP */
    uint8_t gpip_in, gpip_out, aer, ddr, vr, scr, ucr, rsr, tsr;
    uint16_t ier, ipr, isr, imr;
    atari_timer timer[4];

    /* ACIAs and keyboard processor */
    uint8_t kbd_control, kbd_data, kbd_full, midi_control;
    uint16_t fifo[ATARI_IKBD_FIFO]; /* a byte, or 0x100 + pause in ms */
    uint32_t fifo_head, fifo_count;
    uint64_t kbd_event;
    uint8_t command[8], command_size, command_need;
    uint32_t command_skip;    /* bytes of a memory load */
    uint8_t mouse_mode;       /* 0 off, 1 relative, 2 absolute, 3 keys */
    uint8_t joystick_mode;    /* 0 off, 1 events, 2 on request */
    uint8_t mouse_action, mouse_y_up, output_paused, buttons, joystick[2], joystick_sent[2];
    uint8_t threshold_x, threshold_y;
    int32_t mouse_dx, mouse_dy;
    int32_t absolute_x, absolute_y, limit_x, limit_y;
    uint8_t absolute_buttons;
    int64_t clock_shift;      /* seconds from the host's clock to the one that was set */
    uint32_t keys_down[4];

    /* DMA and floppy controller */
    uint16_t dma_mode;
    uint16_t dma_count;
    uint32_t dma_address;
    uint8_t fdc_command, fdc_track, fdc_sector, fdc_data, fdc_status, fdc_type1, fdc_step;
    uint64_t fdc_event, fdc_motor;

    atari_ym ym;
} atari_hardware;

struct xxemul_atari {
    xxemul *e;
    atari_hardware h;
    uint8_t *rom;
    uint32_t rom_base, rom_size;
    atari_disk disk[2];
    uint32_t pixels[ATARI_LINES * 640];
    uint32_t frame[ATARI_LINES * 640];
    uint32_t frame_width, frame_height;
    uint8_t line_width_mixed, line_seen[2];
    uint8_t *image;           /* the program */
    size_t image_size;
    int kind, started;
    int exit_code;            /* -1: runs */
    xxemul_status terminal;
    char error[192];
    uint8_t waiting;          /* the last step was a TOS call that waits: 1 for a key, 2 for time */
    struct atari_tos *tos;    /* the built-in TOS; NULL with a ROM */
    struct atari_gem *gem;
};

static inline uint16_t get16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline uint32_t get32(const uint8_t *p) { return ((uint32_t)get16(p) << 16) | get16(p + 2); }
static inline void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void put32(uint8_t *p, uint32_t v)
{
    put16(p, v >> 16);
    put16(p + 2, v);
}

/* The video chip owns every other pair of cycles on the bus. */
static inline uint64_t atari_instruction_clock(uint64_t clock, uint32_t extra, uint32_t lead, uint32_t words)
{
    uint64_t start = (clock + lead + 3u) & ~(uint64_t)3;
    return start + words * 4u + extra - lead;
}

/* The same for a processor of any speed. A faster one does not wait for the bus. */
static inline uint64_t atari_processor_clock(uint64_t clock, uint32_t extra, uint32_t lead, uint32_t words, uint32_t speed, uint32_t *part)
{
    if (speed > 1u) {
        uint64_t cycles = atari_instruction_clock(0, extra, lead, words) + *part;
        *part = (uint32_t)(cycles % speed);
        return clock + cycles / speed;
    }
    return atari_instruction_clock(clock, extra, lead, words);
}

/* Host accesses to guest memory (RAM and ROM; nothing happens elsewhere). */
uint8_t *atari_memory(xxemul_atari *at, uint32_t address, uint32_t size, int writing);
uint32_t atari_peek(xxemul_atari *at, uint32_t address, unsigned size);
void atari_poke(xxemul_atari *at, uint32_t address, unsigned size, uint32_t value);
void atari_fail(xxemul_atari *at, xxemul_status status, const char *message);

/* Hardware. */
void atari_reset(xxemul_atari *at);
void atari_run_until(xxemul_atari *at, uint64_t clock);
void atari_ikbd_send(xxemul_atari *at, const uint8_t *bytes, unsigned size);
void atari_ikbd_write(xxemul_atari *at, uint8_t value);
void atari_ikbd_mouse(xxemul_atari *at, int dx, int dy);
void atari_ikbd_buttons(xxemul_atari *at, uint8_t buttons);
void atari_ikbd_joystick(xxemul_atari *at, unsigned port, uint8_t state);
void atari_ikbd_key(xxemul_atari *at, uint8_t scan, int pressed);
int atari_type_character(xxemul_atari *at, uint8_t character, uint8_t scan);
int atari_ikbd_idle(const xxemul_atari *at);
void atari_ym_write(xxemul_atari *at, unsigned reg, uint8_t value);
int atari_disk_load(atari_disk *disk, const uint8_t *data, size_t size);
void atari_disk_free(atari_disk *disk);
int atari_disk_save(atari_disk *disk);
/* Copies sectors between a disk and memory. 0: outside the disk. */
int atari_disk_sector(atari_disk *disk, unsigned track, unsigned side, unsigned sector, uint8_t **data);

/* Programs: the size of TEXT, DATA and BSS (0: not a program), and loading at
 * a basepage, whose other fields the caller sets. */
uint32_t atari_program_size(const uint8_t *image, size_t size);
int atari_program_load(xxemul_atari *at, uint32_t basepage, const uint8_t *image, size_t size, int labels);

/* Built-in TOS. */
int atari_tos_create(xxemul_atari *at);
void atari_tos_disk_changed(xxemul_atari *at, unsigned drive);
int atari_tos_mount(xxemul_atari *at, unsigned drive, const char *directory);
int atari_tos_start(xxemul_atari *at, const char *program, const char *workdir, int argc, const char *const *argv);
int atari_tos_call(xxemul_atari *at, uint16_t opcode);
void atari_tos_destroy(xxemul_atari *at);
int atari_tos_console(const xxemul_atari *at);

#endif
