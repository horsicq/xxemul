/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The built-in TOS: what GEMDOS/BIOS/XBIOS and GEM share. */
#ifndef XXEMUL_ATARIST_TOS_H
#define XXEMUL_ATARIST_TOS_H

#include "xxemul_atarist_machine.h"

/* RAM below the first program. */
enum {
    TOS_STUBS = 0x800,
    TOS_IOREC = 0xc00,       /* AUX, keyboard, MIDI: 14 bytes each */
    TOS_KBDV = 0xc40,
    TOS_KEYTBL = 0xc80,
    TOS_KEY_BUFFER = 0xd00,
    TOS_PACKET = 0xe00,
    TOS_VBL_LIST = 0xe40,
    TOS_BPB = 0xe80,
    TOS_KEYS = 0x1000,       /* three tables of 128 keys */
    TOS_HEADER = 0x1300,
    TOS_SHELL = 0x1400,      /* basepage of the program that starts programs */
    TOS_ENVIRONMENT = 0x1500,
    TOS_LINEA = 0x1a00,
    TOS_FONTS = 0x1b00,      /* headers of the 6x6, 8x8 and 8x16 fonts */
    TOS_OFFSETS = 0x1c10,
    TOS_FONT8 = 0x2000,
    TOS_FONT16 = 0x2800,
    TOS_FONT6 = 0x3800,
    TOS_OFFSETS6 = 0x3d00,
    TOS_STACK = 0x6000,      /* the supervisor stack ends here */
    TOS_GEM = 0x6000,
    TOS_MEMBOT = 0x10000
};

/* Opcodes of the stubs, ATARI_CALL + n. */
enum {
    CALL_GEMDOS = 1, CALL_GEM = 2, CALL_TERMINATE = 3, CALL_SHELL = 4, CALL_REBOOT = 5, CALL_VBL = 6, CALL_TIMER = 7, CALL_IKBD = 8, CALL_MOUSE = 9,
    CALL_LINEA = 10, CALL_GEM_RETURN = 11, CALL_BIOS = 13, CALL_XBIOS = 14, CALL_EXCEPTION = 0x40
};

enum { TOS_FILES = 48, TOS_PROCESSES = 16, TOS_BLOCKS = 512, TOS_SEARCHES = 16, TOS_PATH = 260 };
/* Targets of the standard handles besides files. */
enum { DEVICE_CON = -1, DEVICE_AUX = -2, DEVICE_PRN = -3 };

enum {
    E_OK = 0, E_CTRL = -32, E_FILNF = -33, E_PTHNF = -34, E_NHNDL = -35, E_ACCDN = -36, E_IHNDL = -37, E_NSMEM = -39, E_IMBA = -40, E_DRIVE = -46,
    E_NMFIL = -49, E_RANGE = -64, E_PLFMT = -66, E_GSBF = -67
};

typedef struct tos_process {
    int used;
    uint32_t basepage, dta;
    int parent;
    int loaded;              /* memory comes back when it ends */
    int16_t standard[6];
    uint8_t drive;
    char directory[16][TOS_PATH]; /* "" or "\DIR", without a final separator */
    xxemul_m68k_state caller;
    uint32_t caller_pc;
    int exit_code;
} tos_process;

typedef struct tos_file {
    xx_io_device *io;
    uint32_t references;
    int8_t drive;
    uint8_t mode;            /* 0 read, 1 write, 2 both */
    uint8_t written;
    uint8_t opened;          /* its handle (slot + 6) is valid */
    int8_t owner;            /* the process that opened it */
    int8_t duplicate;        /* 1 + the file that Fdup gave this handle for */
    char path[TOS_PATH];     /* host path, for its time */
} tos_file;

typedef struct tos_entry {
    char name[14];
    uint8_t attributes;
    uint16_t time, date;
    uint32_t size;
} tos_entry;

typedef struct tos_search {
    tos_entry *entries;
    uint32_t count, next, serial;
} tos_search;

typedef struct tos_block {
    uint32_t address, size;
    int owner;               /* process, or -1: free */
} tos_block;

typedef struct atari_tos {
    char *root[16];          /* host folders; drives A and B also hold disks */
    xxemul_fat *fat[2];
    tos_process process[TOS_PROCESSES];
    int current;
    tos_file file[TOS_FILES];
    tos_search search[TOS_SEARCHES];
    uint32_t search_serial;
    tos_block block[TOS_BLOCKS];
    unsigned block_count;

    char name[TOS_PATH];     /* the main program, as the guest sees it */
    char tail[128];
    int stage, console, exit_code, rez;
    char boot_entry[16][14];
    unsigned boot_count, boot_next;

    /* console */
    int cursor_x, cursor_y, saved_x, saved_y, cursor_shown, cursor_drawn, blink, blink_rate, cursor_flags;
    int foreground, background, inverse, wrap;
    int escape, escape_x;
    uint8_t line[256];
    int line_active, line_size;

    /* keyboard */
    uint8_t shift, packet[8];
    unsigned packet_size, packet_need;
    uint32_t repeat_key;
    unsigned repeat_count, repeat_delay, repeat_rate, tick;
    uint32_t sound;          /* Dosound list */
    unsigned sound_delay;
    uint8_t sound_value;
    uint32_t random;
    int64_t time_offset;
    uint8_t joystick[2];     /* as the last packets said */

    uint64_t wait_until;
} atari_tos;

/* The frame of a trap: where its arguments are. */
uint32_t tos_arguments(xxemul_atari *at);
int tos_key_ready(xxemul_atari *at);
int tos_key_read(xxemul_atari *at, uint32_t *key);
/* The key, or 0 and the reason to wait is set. */
int tos_key_wait(xxemul_atari *at, uint32_t *key);
int tos_wait(xxemul_atari *at, int reason);
void tos_console_byte(xxemul_atari *at, uint8_t c);
void tos_set_resolution(xxemul_atari *at, int rez);
int tos_guest_string(xxemul_atari *at, uint32_t address, char *text, size_t capacity);
int tos_split_path(xxemul_atari *at, const char *path, unsigned *drive, char *out);
/* The entries of a folder that fit an 8.3 pattern; -1 on an error. */
int tos_list(xxemul_atari *at, unsigned drive, const char *directory, const char *pattern, unsigned attributes, tos_entry **entries);
uint8_t *tos_read_file(xxemul_atari *at, const char *path, uint32_t *size);
uint32_t tos_allocate(xxemul_atari *at, uint32_t size);
int tos_free(xxemul_atari *at, uint32_t address);
int32_t tos_execute(xxemul_atari *at, int mode, const char *path, uint32_t tail, uint32_t environment);
void tos_drive_exists(xxemul_atari *at, uint32_t *map);
uint32_t tos_screen(xxemul_atari *at);
void tos_mouse_packet(xxemul_atari *at, uint32_t packet);

/* GEM (trap #2) and Line-A. 0: not handled, 1: done, 2: again. */
int atari_gem_create(xxemul_atari *at);
void atari_gem_destroy(xxemul_atari *at);
int atari_gem_call(xxemul_atari *at);
int atari_gem_return(xxemul_atari *at);
int atari_linea_call(xxemul_atari *at);
void atari_gem_mouse(xxemul_atari *at, int dx, int dy, int buttons);
void atari_gem_resolution(xxemul_atari *at);
void atari_gem_terminate(xxemul_atari *at, int process);
void atari_gem_vbl(xxemul_atari *at);
/* A program is about to start: one that is not for the text screen gets the desktop. */
void atari_gem_program(xxemul_atari *at, const char *name);

#endif
