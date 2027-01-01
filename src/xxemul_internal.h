/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_INTERNAL_H
#define XXEMUL_INTERNAL_H

#include "xxemul/xxemul.h"
#include "xxemul/xxemul_devices.h"

#include <cdisasm/cdisasm.h>
#include <cdisasm/cdisasm_format.h>
#include <xxfclib/io/xx_io.h>
#include <xxfclib/memory/xx_memory.h>
#include <string.h>

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* msvcrt-based MinGW (for example Qt's MinGW 13.1) has no C11 timespec_get or
 * TIME_UTC; the Win16 and Windows guest clocks use them. */
#if defined(__MINGW32__) && !defined(_UCRT) && !defined(TIME_UTC)
#include <sys/timeb.h>
#define TIME_UTC 1
static inline int xxemul_mingw_timespec_get(struct timespec *now, int base)
{
    struct __timeb64 value;
    if (base != TIME_UTC) return 0;
    _ftime64(&value);
    now->tv_sec = (time_t)value.time;
    now->tv_nsec = (long)value.millitm * 1000000L;
    return base;
}
#define timespec_get xxemul_mingw_timespec_get
#endif

xxemul_status xxemul_dos_absolute_disk(xxemul *emulator, int writing);
xxemul_status xxemul_dos_attach_floppy(xxemul *emulator, char drive, const char *path);
uint16_t xxemul_dos_floppy_ioctl(xxemul *emulator, unsigned drive, uint16_t function);

int xxemul_display_ascii_glyph_pixel(uint8_t character, unsigned x, unsigned y);
/* One row of an 8-pixel-wide ROM font glyph of the given height, leftmost pixel in bit 7. */
uint8_t xxemul_display_font_row(uint8_t character, unsigned height, unsigned row);

typedef struct xxemul_amigaos xxemul_amigaos;
typedef struct xxemul_windows xxemul_windows;
typedef struct xxemul_linux_process xxemul_linux_process;
typedef struct xxemul_darwin xxemul_darwin;
typedef struct xxemul_os2 xxemul_os2;
typedef struct xxemul_win16 xxemul_win16;
typedef struct xxemul_elf_shared xxemul_elf_shared;
typedef struct xxemul_x86_decode_cache_entry xxemul_x86_decode_cache_entry;
typedef struct xxemul_vga_planar xxemul_vga_planar;
typedef struct xxemul_audio_state xxemul_audio_state;

typedef struct xxemul_pc_speaker {
    uint32_t reload;
    uint32_t phase;
    uint16_t latch;
    uint8_t flags;
    uint8_t access;
    uint8_t mode;
    uint8_t latch_valid;
    uint8_t read_high;
    uint8_t write_high;
    uint8_t write_low;
} xxemul_pc_speaker;

typedef struct xxemul_pit0 {
    uint32_t reload;
    uint32_t next_reload;
    uint32_t clocks_left;
    uint16_t latched_count;
    uint8_t mode;
    uint8_t access;
    uint8_t output_high;
    uint8_t write_enabled;
    uint8_t write_low;
    uint8_t write_high;
    uint8_t read_high;
    uint8_t latch_valid;
} xxemul_pit0;

typedef struct xxemul_x86_segment_cache {
    uint32_t base;
    uint32_t limit;
    uint8_t access;
    uint8_t flags;
    uint8_t valid;
} xxemul_x86_segment_cache;

typedef struct xxemul_dpmi_memory_block {
    uint32_t base;
    uint32_t size;
    uint32_t handle;
} xxemul_dpmi_memory_block;

/* Host-owned DPMI interrupt entries use actual protected code and IDT gates.
 * Keep the descriptor outside the client allocator's ordinary low selectors. */
#define XXEMUL_DPMI_CLIENT_RPL 3u
#define XXEMUL_DPMI_GATE_DPL 0x60u
#define XXEMUL_DPMI_HOST_SELECTOR (0x0ff8u | XXEMUL_DPMI_CLIENT_RPL)
#define XXEMUL_DPMI_HOST_CODE_BASE 0x0f0000u
#define XXEMUL_DPMI_HOST_VECTOR_BASE 0x0400u
#define XXEMUL_DPMI_IDT_BASE 0x101000u
#define XXEMUL_DPMI_STACK_SELECTOR (0x0ff0u | XXEMUL_DPMI_CLIENT_RPL)
#define XXEMUL_DPMI_EXCEPTION_STACK_SELECTOR (0x0fe0u | XXEMUL_DPMI_CLIENT_RPL)
#define XXEMUL_DPMI_CALLBACK_SLOTS 16u
#define XXEMUL_DPMI_TRANSITIONS 8u
#define XXEMUL_DPMI_HEAP_BASE UINT32_C(0x200000)
#define XXEMUL_DPMI_HEAP_DEFAULT_LIMIT UINT32_C(0x1200000)

#define XXEMUL_DOS_ROM_SEGMENT 0xf000u
#define XXEMUL_DOS_INT21_THUNK_OFFSET 0x0100u
#define XXEMUL_DOS_INT10_THUNK_OFFSET 0x0110u
#define XXEMUL_DOS_INT16_THUNK_OFFSET 0x0120u
#define XXEMUL_DOS_INT2F_THUNK_OFFSET 0x0130u
#define XXEMUL_DOS_INT09_THUNK_OFFSET 0x0140u
#define XXEMUL_DOS_INT15_THUNK_OFFSET 0x0160u
#define XXEMUL_DOS_INT33_THUNK_OFFSET 0x0170u
#define XXEMUL_DOS_INT11_THUNK_OFFSET 0x0190u
/* BIOS services that the dispatcher handles but that programs also reach via the
 * IVT (int86/geninterrupt far-call the vector), so each needs an IRET stub and a
 * thunk-offset->vector mapping; without them the far-call lands at 0000:0000. */
#define XXEMUL_DOS_INT12_THUNK_OFFSET 0x01a0u
#define XXEMUL_DOS_INT13_THUNK_OFFSET 0x01b0u
#define XXEMUL_DOS_INT14_THUNK_OFFSET 0x01c0u
#define XXEMUL_DOS_INT17_THUNK_OFFSET 0x01d0u
#define XXEMUL_DOS_INT1A_THUNK_OFFSET 0x01e0u
#define XXEMUL_DOS_INT67_THUNK_OFFSET 0x01f0u /* LIM EMS handler entry (INT 67h). */
#define XXEMUL_DOS_XMS_INT_THUNK_OFFSET 0x01f8u /* INT 6Bh IRET stub the XMS entry uses. */
#define XXEMUL_DOS_XMS_ENTRY_OFFSET 0x01fcu     /* XMS driver far-call entry: int 6Bh; retf. */
#define XXEMUL_DOS_XMS_VECTOR 0x6bu
/* 16-byte VGA static functionality table in the ROM segment (past the thunks),
 * returned by INT 10h AH=1Bh so a guest's VGA path reads valid capabilities. */
#define XXEMUL_DOS_VGA_FUNC_TABLE_OFFSET 0x0200u
/* A lone IRET in the ROM segment for vectors that have no handler. */
#define XXEMUL_DOS_IRET_STUB_OFFSET 0x1060u
/* A lone RETF: the character map call of INT 21h AH=38h. */
#define XXEMUL_DOS_RETF_STUB_OFFSET 0x1070u
/* ROM fonts (INT 10h AX=1130h). FA6Eh is the fixed PC BIOS place of the first 128 8x8 glyphs. */
#define XXEMUL_DOS_FONT_8X16_OFFSET 0xd000u
#define XXEMUL_DOS_FONT_8X14_OFFSET 0xe000u
#define XXEMUL_DOS_FONT_8X8_HIGH_OFFSET 0xf000u
#define XXEMUL_DOS_FONT_8X8_OFFSET 0xfa6eu

typedef struct xxemul_dpmi_callback {
    uint32_t procedure_offset, packet_offset;
    uint16_t procedure_selector, packet_selector, stack_alias;
    uint8_t active;
} xxemul_dpmi_callback;

typedef struct xxemul_dpmi_transition {
    xxemul_x86_state state;
    xxemul_x86_segment_cache segments[6];
    xxemul_mode mode;
    uint32_t cr0, packet_offset;
    uint16_t packet_selector, real_ss, real_sp;
    uint8_t kind, callback, resume_host, vector, real_port92, real_kbc;
} xxemul_dpmi_transition;

#define XXEMUL_DOS_KBC_QUEUE_CAPACITY 512u
typedef struct xxemul_kbc_byte {
    uint16_t bios_key;
    uint8_t scan;
} xxemul_kbc_byte;

typedef struct xxemul_dos_keyboard {
    xxemul_kbc_byte queue[XXEMUL_DOS_KBC_QUEUE_CAPACITY];
    uint16_t head, count, break_reserve;
    uint16_t make_slot, make_usage;
    uint16_t irq_bios_key;
    uint8_t held[32];
    uint8_t irq_data_read;
} xxemul_dos_keyboard;

typedef struct xxemul_dos_mouse_button {
    uint16_t presses, releases;
    uint16_t press_x, press_y, release_x, release_y;
} xxemul_dos_mouse_button;

typedef struct xxemul_dos_mouse {
    uint16_t x, y, min_x, min_y, max_x, max_y, default_max_y;
    int16_t motion_x, motion_y, visibility;
    uint8_t enabled, video_mode, buttons;
    xxemul_dos_mouse_button button[3];
    xxemul_video_cursor shape;
} xxemul_dos_mouse;

#define XXEMUL_DOS_JOYSTICK_MAX 0x3ffu     /* Largest resistive reading / one-shot pulse length. */
#define XXEMUL_DOS_JOYSTICK_CENTER 0x200u  /* Reading for a centered axis (mid scale). */

#define XXEMUL_DOS_UART_RX 16u             /* Receive FIFO depth per COM port. */

typedef struct xxemul_dos_uart {
    uint8_t ier, lcr, mcr, scr, fcr, dll, dlm; /* 8250/16450 registers. */
    uint8_t rx[XXEMUL_DOS_UART_RX];            /* Receive FIFO. */
    uint8_t rx_head, rx_count;
    uint8_t thre_pending;                      /* Transmit-empty interrupt latched, cleared on IIR read. */
    uint8_t msr;                               /* Modem status: levels (bits 4-7) + deltas (bits 0-3), cleared on read. */
    uint8_t msr_valid;                          /* External modem lines fed (MSR reflects them outside loopback). */
    uint8_t lsr_errors;                        /* Latched LSR line errors (OE/PE/FE/BI, bits 1-4), cleared on LSR read. */
} xxemul_dos_uart;

typedef struct xxemul_dos_joystick {
    uint8_t enabled;
    uint8_t buttons;          /* Bit per button, 1 = pressed (BIOS reports inverted). */
    uint16_t axis[4];         /* Resistive reading per axis, 0..XXEMUL_DOS_JOYSTICK_MAX; center default. */
    uint16_t strobe[4];       /* Reads elapsed on port 201h since the last write, per axis one-shot. */
} xxemul_dos_joystick;

/* Sound Blaster DSP at I/O base 0x220. Enough to satisfy detection (reset
 * handshake returns 0xAA on the read-data port) and keep DSP command parsing in
 * sync. Playback commands are accepted and self-complete; no real DMA audio. */
typedef struct xxemul_dos_sb {
    uint8_t enabled;          /* 1 = respond on the SB port block (base..base+0xf). */
    uint16_t base;            /* I/O base, default 0x220. */
    uint8_t reset_stage;      /* 1 after a '1' write to the reset port, awaiting '0'. */
    uint8_t read_fifo[16];    /* Bytes the DSP has queued for the host (read via 0x22A). */
    uint8_t read_head;
    uint8_t read_count;
    uint8_t last_read;        /* Returned when the read FIFO is empty. */
    uint8_t command;          /* DSP command awaiting its data bytes, or 0. */
    uint8_t need;             /* Data bytes still expected for `command`. */
    uint8_t got;              /* Data bytes collected so far. */
    uint8_t data[4];          /* Collected command data bytes. */
    uint8_t speaker;          /* DSP speaker on/off (cosmetic). */
    uint8_t test_reg;         /* Last byte written with the DSP write-test command. */
    uint8_t irq;              /* IRQ line of the card (default 7). */
    uint8_t irq_pending;      /* Block-complete request latched for the PIC. */
    uint8_t irq_in_service;   /* The card's IRQ handler is running (cleared on EOI). */
    uint8_t time_constant;    /* DSP 40h: rate = 1000000 / (256 - tc). */
    uint8_t playing;          /* A DMA transfer is being clocked. */
    uint8_t auto_init;        /* Auto-initialise mode: the block repeats. */
    uint16_t block_length;    /* DSP 48h block size minus one. */
    uint32_t block_clocks;    /* PIT clocks one block lasts. */
    uint32_t clocks_left;     /* PIT clocks until the current block completes. */
    /* 8237 DMA controller, channels 0-3 (ports 00h-0Fh): the registers a
     * driver programs and reads back to find the play position. The current
     * address and count move at the DSP sample rate while a block plays. */
    uint16_t dma_base_address[4];
    uint16_t dma_base_count[4];
    uint16_t dma_address[4];
    uint16_t dma_count[4];
    uint8_t dma_mode[4];
    uint8_t dma_mask;         /* Bit n set = channel n masked. */
    uint8_t dma_flipflop;     /* 0 = next byte is the low one. */
    uint64_t dma_fraction;    /* Sample-clock remainder carried between advances. */
    uint8_t dma_page[4];      /* Address bits 16-23 per channel (ports 87h, 83h, 81h, 82h). */
    uint8_t e2_value;         /* DSP E2h identification accumulator, AAh after a reset. */
    uint8_t e2_count;         /* E2h bytes received since the reset. */
    uint8_t dma_output;       /* The running transfer is 8-bit PCM for the DAC. */
    int8_t dac;               /* Level the DAC holds, 0 = centre. */
} xxemul_dos_sb;

/* LIM EMS 4.0 expanded memory (INT 67h): a backing pool paged through a 64 KiB
 * frame (four 16 KiB physical pages). Allocated lazily on first use. */
#define XXEMUL_EMS_TOTAL_PAGES 256u   /* 256 * 16 KiB = 4 MiB of expanded memory. */
#define XXEMUL_EMS_HANDLES 256u
#define XXEMUL_EMS_PAGE_SIZE 0x4000u
typedef struct xxemul_dos_ems {
    uint8_t *mem;                 /* total_pages * 16 KiB, or NULL until first alloc. */
    uint16_t frame_seg;           /* Page-frame segment (default 0xE000). */
    int32_t phys_page[4];         /* Global EMS page mapped into each frame slot, -1 = none. */
    int32_t saved_phys[4];        /* Page map saved by fn 47h, restored by fn 48h. */
    uint8_t page_owner[XXEMUL_EMS_TOTAL_PAGES]; /* 0 = free, else handle index + 1. */
    struct { uint8_t used; uint16_t base; uint16_t count; } handle[XXEMUL_EMS_HANDLES];
} xxemul_dos_ems;

/* XMS 3.0 (HIMEM) extended-memory blocks, reached by far-calling the driver
 * entry returned by INT 2Fh AX=4310h. Each EMB has its own heap backing. */
#define XXEMUL_XMS_HANDLES 64u
typedef struct xxemul_dos_xms {
    uint8_t a20;              /* A20 gate state (global/local collapsed to one flag). */
    uint8_t hma_allocated;    /* INT 2Fh HMA (fn 01h) claimed. */
    struct { uint8_t used; uint16_t lock; uint32_t size_kb; uint8_t *mem; } handle[XXEMUL_XMS_HANDLES];
} xxemul_dos_xms;

/* AdLib / OPL2 (base 0x388) and OPL3 (dual bank). A full register file plus the
 * two timers and status byte needed for driver detection; a sound sink can read
 * `regs` to synthesize the nine (OPL2) or eighteen (OPL3) FM channels. */
typedef struct xxemul_dos_opl {
    uint8_t enabled;          /* 1 = respond on 0x388/0x389 (+ SB FM aliases). */
    uint8_t opl3;             /* 1 once the OPL3 enable bit (reg 0x105) is set. */
    uint8_t addr[2];          /* Latched register index per bank (0x388, 0x38A). */
    uint8_t regs[2][256];     /* Register file, bank 0 and bank 1. */
    uint8_t status;           /* Status: bit7 IRQ, bit6 timer1, bit5 timer2. */
    uint8_t t1_running, t2_running, t1_mask, t2_mask;
    uint32_t t1_accum, t2_accum; /* Elapsed PIT clocks toward the next overflow. */
} xxemul_dos_opl;

/* FM synthesis state (xxemul_opl.c); exists only while audio is enabled. */
enum { XXEMUL_OPL_RATE = 49716 };
typedef struct xxemul_opl_operator {
    uint32_t phase;           /* 19-bit position in the period. */
    uint16_t level;           /* Envelope attenuation, 0 (loud) to 511 (silent). */
    uint8_t stage;
    uint8_t key;              /* Bit 0: channel key, bit 1: rhythm key. */
    int16_t last[2];          /* Previous outputs, for feedback. */
} xxemul_opl_operator;
typedef struct xxemul_opl_synth {
    xxemul_opl_operator op[36];
    uint32_t clock;
    uint32_t noise;
    uint16_t log_sine[256];
    uint16_t power[256];
} xxemul_opl_synth;
void xxemul_opl_synth_init(xxemul_opl_synth *synth);
void xxemul_opl_synth_keys(xxemul_opl_synth *synth, const xxemul_dos_opl *chip);
int xxemul_opl_synth_sample(xxemul_opl_synth *synth, const xxemul_dos_opl *chip);

typedef struct xxemul_vga_attribute {
    uint8_t registers[0x15];
    uint8_t address, data_phase;
} xxemul_vga_attribute;

typedef struct xxemul_vga_dac {
    uint32_t colors[256];
    uint8_t initialized, mask, reading;
    uint8_t read_index, write_index, read_channel, write_channel;
} xxemul_vga_dac;

xxemul_vga_dac *xxemul_vga_dac_state(xxemul *emulator);
uint32_t xxemul_dac_rgb6(uint8_t red, uint8_t green, uint8_t blue);

void xxemul_dump_step_history(xxemul *emulator);

/* ---- Safe in-emulator loopback network (feature 8) --------------------------
 * A sandbox socket layer: AF_INET/AF_UNIX stream and datagram sockets that talk
 * only to 127.0.0.1 within the SAME guest. No host network egress ever happens,
 * matching the emulator's deliberately offline posture. Backends (Linux/FreeBSD
 * syscalls, Winsock, DOS packet driver) map their own fd/handle model onto these
 * abstract socket ids and translate the returned negative Linux-style errno. */
#define XXEMUL_NET_SOCKETS 64u
#define XXEMUL_NET_BACKLOG 16u
#define XXEMUL_NET_LOOPBACK 0x7f000001u /* 127.0.0.1, host byte order */

typedef struct xxemul_net_socket {
    uint8_t used;      /* slot allocated */
    uint8_t domain;    /* 1 = AF_UNIX, 2 = AF_INET (only these two) */
    uint8_t type;      /* 1 = SOCK_STREAM, 2 = SOCK_DGRAM */
    uint8_t state;     /* 0 free, 1 created, 2 bound, 3 listening, 4 connected, 5 closed */
    uint8_t nonblock;  /* O_NONBLOCK / FIONBIO */
    uint32_t local_ip; /* host byte order */
    uint16_t local_port;
    uint32_t peer_ip;
    uint16_t peer_port;
    int peer;          /* connected stream peer slot, or -1 */
    int backlog[XXEMUL_NET_BACKLOG]; /* listener: accepted-but-unaccepted server slots */
    uint8_t backlog_count;
    uint8_t *rx;       /* receive FIFO (stream: raw bytes; dgram: framed records) */
    size_t rx_len, rx_cap, rx_head;
} xxemul_net_socket;

typedef struct xxemul_net {
    xxemul_net_socket socks[XXEMUL_NET_SOCKETS];
    uint16_t next_ephemeral; /* rolling ephemeral local port for connect() */
} xxemul_net;

/* All return >= 0 on success or a negative Linux-style errno on failure. */
xxemul_net *xxemul_net_state(xxemul *emulator);          /* lazily allocates */
void xxemul_net_destroy(xxemul *emulator);
int xxemul_net_open(xxemul *emulator, int domain, int type);
int xxemul_net_bind(xxemul *emulator, int sock, uint32_t ip, uint16_t port);
int xxemul_net_listen(xxemul *emulator, int sock, int backlog);
int xxemul_net_connect(xxemul *emulator, int sock, uint32_t ip, uint16_t port);
int xxemul_net_accept(xxemul *emulator, int sock, uint32_t *peer_ip, uint16_t *peer_port);
long xxemul_net_send(xxemul *emulator, int sock, const uint8_t *data, size_t len);
long xxemul_net_sendto(xxemul *emulator, int sock, const uint8_t *data, size_t len, uint32_t ip, uint16_t port);
long xxemul_net_recv(xxemul *emulator, int sock, uint8_t *data, size_t len);
long xxemul_net_recvfrom(xxemul *emulator, int sock, uint8_t *data, size_t len, uint32_t *ip, uint16_t *port);
int xxemul_net_close(xxemul *emulator, int sock);
int xxemul_net_shutdown(xxemul *emulator, int sock, int how);
int xxemul_net_set_nonblock(xxemul *emulator, int sock, int on);
/* Would a read (or accept), or a write, go on at once? data gets the size waiting. */
int xxemul_net_ready(xxemul *emulator, int sock, int write, uint64_t *data);
int xxemul_net_getsockname(xxemul *emulator, int sock, uint32_t *ip, uint16_t *port);
int xxemul_net_getpeername(xxemul *emulator, int sock, uint32_t *ip, uint16_t *port);

struct xxemul {
    xxemul_arch arch;
    xxemul_mode mode;
    cdisasm_cpu_id cpu_id;
    uint32_t decode_mode;
    cdisasm_decode_flags decode_flags;
    union {
        xxemul_ppc_state ppc;
        xxemul_spu_state spu;
        xxemul_mos65xx_state mos65xx;
        xxemul_z80_state z80;
        xxemul_m680x_state m680x;
        xxemul_ia64_state ia64;
        xxemul_riscv_state riscv;
        xxemul_sparc_state sparc;
    };
    uint32_t z80_bc_alt, z80_de_alt, z80_hl_alt;
    uint16_t z80_af_alt;
    uint8_t z80_i, z80_r, z80_iff1, z80_iff2;
    xxemul_x86_decode_cache_entry *x86_decode_cache;
#if XXEMUL_ENABLE_M68K
    struct xxemul_m68k_fast_entry *m68k_fast_cache;
#endif
    uint64_t region_address;
    size_t region_size;
    uint8_t *region_data;
    xxemul_image_format s19_format;
    int cbm_prg_loaded;
    struct xxemul_atari *atari; /* the Atari ST machine */
    xxemul_amigaos *amigaos;
    uint32_t amiga_hunk_base, amiga_hunk_end;
    struct xxemul_m68k_labels *m68k_labels;
    xxemul_windows *windows;
    xxemul_linux_process *linux_process;
    xxemul_darwin *darwin;
    uint32_t macho_cpu_subtype;
    xxemul_image_format standalone_macho;
    xxemul_image_format macho_selected_format;
    xxemul_os2 *os2;
    int os2_lx_descriptor_reservation;
    xxemul_win16 *win16;
    /* Disk images requested before the Windows process exists (it is created at
     * start). Flushed into the process by xxemul_windows_apply_pending_images. */
    struct {
        char drive;
        char *path;
        int writable;
    } pending_windows_images[26];
    size_t pending_windows_image_count;
    char *pending_windows_drives[26]; /* host folders for D..Z, normalized */
    int halted;
    int dos_mode;
    uint32_t dos_int21_frame; /* 0x10000 | SP of the real-mode INT 21h return frame being served, else 0 */
    uint8_t dos_dpmi_real_call; /* DPMI 0300h runs a DOS service for real mode while PE stays set */
    int dos_exe_rules; /* XXEMUL_DOS_EXE: load any MZ image, also in EXEC, as MS-DOS does */
    /* Until the program's first DOS call, a drive mounted after start that holds the program renames it in the
     * environment (DOS 3+ program path), e.g. D:\BIN\TPC.EXE rather than C:\TPC.EXE. */
    int dos_program_renamable;
    /* Protected x86 segmentation without the DOS operating-system personality. */
    int x86_segmented;
    uint16_t psp_segment;
    uint16_t dos_dta_segment;
    uint8_t dos_dta_selector; /* the DTA was set by a DPMI client in protected mode: dos_dta_segment is a selector */
    uint16_t dos_dta_offset;
    xx_io_device *dos_floppy[2];
    uint8_t exit_code;
    uint8_t video_mode;
    uint16_t dos_vbe_mode;   /* Current VESA VBE mode (0 = none/VGA), set by INT 10h AX=4F02. */
    uint16_t dos_vbe_bank;   /* Current VBE window-A bank (AX=4F05). */
    uint8_t dos_cdrom_drives; /* MSCDEX CD-ROM drive count (0 = none mounted). */
    uint8_t dos_cdrom_first;  /* First CD-ROM drive letter index (0 = A:). */
    uint8_t dos_cmos_index;   /* Selected CMOS/RTC register (port 0x70). */
    uint8_t dos_cmos_init;    /* CMOS RAM seeded flag. */
    uint8_t dos_cmos_ram[128];/* CMOS RAM + RTC status registers. */
    uint32_t dos_rtc_accum;   /* PIT-clock accumulator for the RTC periodic IRQ8. */
    uint8_t dos_irq8_pending; /* RTC (IRQ8, slave IRQ0) request latched, awaiting delivery. */
    uint8_t dos_irq8_in_service; /* IRQ8 handler running (cleared on slave EOI). */
    int dos_rtc_last_sec;     /* Last RTC second seen, for once-per-second update/alarm flags (-1 = unset). */
    xxemul_vga_planar *vga_planar;
    xxemul_vga_attribute vga_attribute;
    xxemul_vga_dac vga_dac;
    uint8_t cursor_row;
    uint8_t cursor_column;
    uint8_t text_attribute;
    uint8_t cga_color_select; /* CGA port 3D9h: palette/intensity/background */
    uint8_t cga_mode_control; /* CGA port 3D8h: mode control */
    uint16_t key_queue[32];
    uint8_t key_head;
    uint8_t dos_pending_scan;
    uint8_t key_count;
    uint8_t dos_key_hint, dos_hid_modifiers;
    /* The line editor of terminal guests (xxemul_console_read). */
    uint8_t console_mode, console_used, console_ready, console_after_cr;
    uint8_t console_redirected, console_pending, output_kind[2];
    uint8_t console_input_sized;  /* the two values below are known */
    uint64_t console_input_size, console_input_base;
    uint16_t console_size, console_taken;
    uint8_t console_line[1024];
    xxemul_dos_mouse dos_mouse;
    xxemul_dos_joystick dos_joystick;
    xxemul_dos_sb dos_sb;
    xxemul_dos_opl dos_opl;
    xxemul_dos_ems *dos_ems; /* LIM EMS state, allocated on first INT 67h use. */
    xxemul_dos_xms *dos_xms; /* XMS/HIMEM state, allocated on first XMS call. */
    xxemul_machine_profile machine_profile; /* Virtual hardware the guest probes (video/RAM/fixed disks). */
    int64_t clock_epoch;     /* Guest Unix seconds at timer tick 0, when clock_mode != HOST. */
    uint8_t clock_mode;      /* xxemul_clock_mode: HOST / VIRTUAL / FROZEN. */
    xxemul_volume volume;    /* Guest volume identity (serial/label/capacity). */
    uint8_t serial_ports;    /* Number of COM ports the guest sees (default 1). */
    uint8_t parallel_ports;  /* Number of LPT ports the guest sees (default 1). */
    uint8_t echo_serial;     /* Echo COM output to the stdout stream. */
    uint8_t echo_parallel;   /* Echo LPT output to the stdout stream. */
    void *dos_printer_file;  /* Open FILE* capturing LPT output to a file, or NULL. */
    xxemul_net *net;         /* Loopback socket layer, lazily allocated, or NULL. */
    xxemul_dos_uart uart[4]; /* 8250 state per COM port. */
    xxemul_dos_output_callback output_callback;
    void *output_context;
    xxemul_output_callback stream_output;
    void *stream_output_context;
    xxemul_console_file_callback console_file;
    void *console_file_context;
    xxemul_memory_hook memory_hook;
    void *memory_hook_context;
    int in_step;
    int x86_fetching;
    int x86_rep_partial;
    uint64_t win16_filled_bytes; /* Large REP STOS fills, charged to the Win16 clock. */
    int debug_traps;
    int windows_fault_dispatch;
    int windows_guest_administrator;
    int windows_native_amd64;
    uint64_t windows_managed_limit; /* CIL instructions; zero for the default */
    uint8_t windows_native_dll_count;
    uint8_t windows_native_policy_locked;
    uint8_t windows_default_actctx;
    uint8_t windows_api_set_compatibility;
    xxemul_windows_analysis_profile windows_analysis_profile;
    char windows_native_dlls[XXEMUL_WINDOWS_NATIVE_DLL_MAX_NAMES][XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY];
    /* Immutable identity of the PE input, used by transactional state binding. */
    uint8_t original_image_sha256[32];
    uint64_t original_image_size;
    uint8_t original_image_hash_valid;
    uint64_t fault_address;
    unsigned fault_access;
    int fault_address_valid;
    xxemul_x86_state x86;
    /* Deterministic virtual TSC: one tick per completed decoded native x86
     * instruction dispatch, including guest fault/trap transfers and HLT.
     * Starts at zero on creation, wraps modulo 2^64, and is independent of
     * host time and debugger register/IP writes. OS-service dispatch and
     * failed/undecoded instructions do not advance the counter. */
    uint64_t x86_tsc;
    /* Fault diagnostics: XXEMUL_STEP_TRACE=1 records the last 64 x86
     * instructions (ip/sp/8 bytes) and prints them when a step fails. */
    struct {
        uint64_t ip, sp;
        uint8_t bytes[8];
    } step_ring[64];
    unsigned step_ring_pos;
    int step_trace;
    /* Canonical physical x87/MMX bits. The old numeric cache slots stay at
     * their original offsets so existing machine and thread states can load. */
    uint8_t x87_raw[8][10];
    uint16_t x87_tags;
    union {
        double x87_stack[8];
        struct {
            uint64_t ip, data;
            uint16_t cs, ds, opcode;
        } x87_env;
    };
    uint64_t x87_int_val[8];
    uint8_t x87_is_int[8];
    uint8_t x87_depth;
    uint8_t x87_top;
    uint16_t x87_control;
    uint16_t x87_status;
    /* Modeled architectural state exposed by Windows CONTEXT/FXSAVE. */
    uint64_t x86_debug[6]; /* DR0..DR3, DR6, DR7. */
    uint32_t x86_mxcsr;
    uint32_t windows_exception_code;
    uint64_t arm_break_value[8], arm_watch_value[2];
    uint32_t arm_break_control[8], arm_watch_control[2];
    uint64_t arm_thread_pointer;
    uint8_t arm_thread_pointer_valid;
    xxemul_arm_state arm;
    xxemul_mips_state mips;
    xxemul_m68k_state m68k;
    /* Last exception vector/opcode, including unhandled exceptions. Zero
     * vector means no exception in the most recent step. */
    uint32_t m68k_exception_vector;
    uint16_t m68k_exception_opcode;
    /* TRAP and line-A/F interception, before vector/stack processing. OK
     * completes the instruction; any other result requests normal exception
     * processing. The hook may redirect PC; unchanged PC advances by two. */
    uint32_t m68k_extra_cycles; /* of the last instruction, besides its bus accesses */
    uint32_t m68k_lead_cycles;  /* those of them before the first access to the bus */
    int m68k_bus_error;         /* the pending access fault is a bus error */
    xxemul_status (*m68k_trap_hook)(xxemul *, uint32_t, uint16_t, void *);
    void *m68k_trap_context;
    uint32_t mips_branch_target;
    int mips_delay_pending;
    uint32_t mips_fpr[32]; /* Pairs: see xxemul_mips_fp.h. */
    uint32_t ppc_fpscr;
    uint64_t ppc_vsr[64][2]; /* The floating and vector registers: see xxemul_ppc_fp.h. */
    uint32_t mips_fcsr; /* Except for the separately packed FCC bits. */
    uint8_t mips_fcc;
    /* Words the decoder has accepted, and for which processor: decoding every step again is most of the time. */
    struct {
        uint32_t word, name;
    } mips_seen[1024];
    uint64_t mips_seen_flags;
    uint32_t mips_seen_cpu;
    uint32_t mips_reservation;
    int mips_reservation_valid;
    uint8_t dos_port_92;
    uint8_t dos_kbc_output;
    uint8_t dos_kbc_command;
    uint8_t dos_kbc_data;
    uint8_t dos_kbc_data_ready;
    xxemul_dos_keyboard dos_keyboard;
    uint8_t dos_pic_master_mask;
    uint8_t dos_pic_slave_mask;
    uint8_t dos_pic_master_stage;
    uint8_t dos_pic_slave_stage;
    uint8_t dos_pic_master_icw4;
    uint8_t dos_pic_master_read_isr;
    uint8_t dos_pic_slave_icw4;
    uint8_t dos_pic_master_offset;
    uint8_t dos_pic_slave_offset;
    uint8_t dos_vga_retrace;
    uint8_t dos_pit_counter;
    uint32_t dos_pit_clocks_per_instruction;
    uint32_t dos_pit_programmed_limit; /* 0 = none; see xxemul_dos_set_programmed_clock_limit. */
    uint32_t dos_clock_step, dos_clock_step_protected; /* parts of a PIT clock per instruction; 0 = the quantum above */
    uint32_t dos_clock_part;                           /* the part of a PIT clock that has run */
    uint64_t dos_clock_total;                          /* PIT clocks since the start */
    xxemul_pit0 dos_pit0;
    xxemul_pc_speaker pc_speaker;
    xxemul_audio_state *audio;
    uint32_t dos_cr0;
    uint32_t dos_cr2;
    uint32_t dos_pending_page_fault_error;
    /* A protected-mode segment load that failed: 0, or 80000000h | vector << 16 | error code (#GP, #NP, #SS). */
    uint32_t dos_pending_segment_fault;
    uint32_t dos_cr3;
    uint32_t dos_cr4; /* only stored: no PSE or PAE paging */
    uint32_t dos_dr[8];
    uint32_t dos_gdtr_base;
    uint32_t dos_idtr_base;
    uint32_t dos_tr_base;
    uint32_t dos_tr_limit;
    uint32_t dos_ldtr_base;
    uint32_t dos_ldtr_limit;
    uint16_t dos_gdtr_limit;
    uint16_t dos_idtr_limit;
    uint16_t dos_tr_selector;
    uint16_t dos_ldtr_selector;
    uint16_t dos_dpmi_next_selector;
    uint32_t dos_dpmi_heap_limit;
    uint32_t dos_dpmi_heap_next;
    uint32_t dos_dpmi_next_memory_handle;
    xxemul_dpmi_memory_block dos_dpmi_memory[128];
    uint16_t dos_dpmi_dos_segment[512];
    uint8_t dos_dpmi_dos_descriptors[512];
    uint8_t dos_dpmi_segment_aliases[512]; /* GDT entries made by DPMI 0002h: shared, never freed */
    xxemul_x86_segment_cache dos_segments[6];
    uint8_t dos_dpmi_prepared;
    uint8_t dos_dpmi_client32;
    uint8_t dos_irq0_pending;
    uint8_t dos_irq0_in_service;
    uint8_t dos_irq1_pending;
    uint8_t dos_typed_key; /* HID usage held down by xxemul_dos_type_key, 0 when none. */
    uint8_t dos_irq1_in_service;
    uint8_t dos_irq3_in_service; /* COM2/COM4 serial IRQ in service. */
    uint8_t dos_irq4_in_service; /* COM1/COM3 serial IRQ in service. */
    uint8_t dos_irq_shadow;
    /* A real BIOS software-interrupt handler begins with STI, so a hardware IRQ
     * left pending by an IF-clear caller is delivered during the BIOS call.
     * Native BIOS service is instantaneous, so this one-shot reopens IRQ
     * delivery for the step after such a call even when the guest's IF is clear
     * (e.g. a game spinning on INT 1Ah tick reads with interrupts off, relying
     * on the handler's STI to let its hooked INT 08 advance the BIOS tick). */
    uint8_t dos_bios_irq_window;
    uint8_t dos_no_8087;
    uint8_t dos_hlt_waits;   /* HLT with IF set waits for the next interrupt instead of ending the run */
    uint8_t dos_hlt_waiting; /* the CPU sits after such a HLT */
    uint64_t dos_call_next_ip;
    uint8_t dos_context_transfer;
    xxemul_dpmi_callback dos_dpmi_callbacks[XXEMUL_DPMI_CALLBACK_SLOTS];
    /* DPMI 0202h/0203h exception handlers: stored for the client, faults still go through the IDT. */
    uint16_t dos_dpmi_exception_selector[32];
    uint32_t dos_dpmi_exception_offset[32];
    uint32_t dos_dpmi_exception_set;
    xxemul_dpmi_transition dos_dpmi_transitions[XXEMUL_DPMI_TRANSITIONS];
    uint8_t dos_dpmi_transition_depth;
    uint8_t dos_dpmi_resume_host;
    uint8_t dos_dpmi_owner_depth; /* EXEC depth of the process that entered protected mode */
    xxemul_elf_shared *elf_primary;
    uint8_t arm_flat; /* a host-driven shared library: one region without permissions */
    struct xxemul_elf_names *elf_names;
    struct xxemul_elf_image *elf_images;
    char *linux_root; /* host folder with the system files of BSD and Linux programs, or NULL */
    uint8_t elf_as_is; /* the program is mapped as it is in the file: its own dynamic linker relocates it */
    xxemul_mips64_state mips64;
    uint64_t mips64_branch_target;
    uint64_t mips64_reservation;
    int mips64_delay_pending;
    int mips64_reservation_valid;
    unsigned mips64_reservation_size;
    uint64_t mips64_fpr[32]; /* See xxemul_mips64_fp.h; the conditions are mips_fcc. */
    uint64_t mips_thread_pointer; /* set_thread_area; RDHWR $29 reads it */
    uint64_t arm_exclusive_address, arm_exclusive_value[2]; /* A64 load-exclusive */
    unsigned arm_exclusive_size;                            /* bytes, 0 for no reservation */
    uint8_t windows_version;                                /* xxemul_windows_version */
    uint8_t windows_dep;                                    /* xxemul_windows_dep */
    char windows_error[256];                                /* why the chosen Windows cannot start the program */
    uint64_t image_stack_room; /* Part of the region added only for a large PE stack. */
    /* Keep machine fields above this host-only tail (XXEMUL_STATE_CORE_SIZE). */
    xxemul_memory_metrics *memory_metrics;
};

cdisasm_cpu_id xxemul_default_cpu(xxemul_arch arch);
uint64_t xxemul_spu_stack_address(const xxemul *emulator);
uint64_t xxemul_z80_stack_address(const xxemul *emulator);
#if XXEMUL_ENABLE_MIPS
int xxemul_mips_has_classic_semantics(const xxemul *e, const cdisasm_mips_instruction *instruction);
int xxemul_mips_nano_profile(const xxemul *emulator);
#endif
xxemul_arch xxemul_cpu_arch(cdisasm_cpu_id cpu);
xxemul_mode xxemul_default_cpu_mode(cdisasm_cpu_id cpu);
int xxemul_cpu_configure(xxemul *emulator, cdisasm_cpu_id cpu);
size_t xxemul_fetch_bytes(xxemul *emulator, uint64_t pc, uint8_t *buffer, size_t limit);
void xxemul_ppc_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_ppc_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_ppc_format_current(xxemul *emulator, char *buffer, size_t size);
void xxemul_spu_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_spu_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_spu_format_current(xxemul *emulator, char *buffer, size_t size);
void xxemul_riscv_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_riscv_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_riscv_format_current(xxemul *emulator, char *buffer, size_t size);
void xxemul_sparc_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_sparc_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_sparc_format_current(xxemul *emulator, char *buffer, size_t size);
void xxemul_mos65xx_normalize_state(const xxemul *emulator, xxemul_mos65xx_state *state);
void xxemul_mos65xx_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_mos65xx_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_mos65xx_format_current(xxemul *emulator, char *buffer, size_t size);
void xxemul_z80_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_z80_step(xxemul *emulator, xxemul_step_info *info);
uint64_t xxemul_z80_run_fast(xxemul *emulator, uint64_t limit);
size_t xxemul_z80_format_current(xxemul *emulator, char *buffer, size_t size);
void xxemul_m680x_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
void xxemul_ia64_init(xxemul *emulator, uint64_t entry, uint64_t stack_top);
xxemul_status xxemul_ia64_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_ia64_format_current(xxemul *emulator, char *buffer, size_t size);
xxemul_status xxemul_m680x_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_m680x_format_current(xxemul *emulator, char *buffer, size_t size);

xxemul *xxemul_create_empty(xxemul_arch arch, xxemul_mode mode, uint64_t region_address, size_t region_size, xxemul_status *status);

xxemul *xxemul_image_allocate(xxemul_arch arch, xxemul_mode mode, uint64_t base, uint64_t image_span, uint64_t entry, int unix_stack, xxemul_status *status);
xxemul *xxemul_image_allocate_pe(xxemul_arch arch, xxemul_mode mode, uint64_t base, uint64_t image_span, uint64_t entry, uint64_t stack_reserve, xxemul_status *status);
xxemul *xxemul_load_atarist(const uint8_t *image, size_t size, xxemul_status *status);
xxemul_status xxemul_atarist_start(xxemul *e, const char *program, const char *workdir, int argc, const char *const *argv);
/* Optional, exact image labels. Finish sorting once after loading. */
void xxemul_m68k_add_label(xxemul *e, uint32_t address, const char *scope, const uint8_t *text, size_t length);
void xxemul_m68k_finish_labels(xxemul *e);
xxemul *xxemul_load_amigahunk(const uint8_t *image, size_t size, uint64_t base, xxemul_status *status);
xxemul *xxemul_load_pe(xxemul_image_format format, const uint8_t *image, size_t image_size, xx_io_device *io, uint64_t image_base, xxemul_status *status);
xxemul *xxemul_load_elf(xxemul_image_format format, const uint8_t *image, size_t image_size, xx_io_device *io, uint64_t image_base, const char *path, xxemul_status *status);
void xxemul_elf_primary_destroy(xxemul *emulator);
const char *xxemul_elf_symbol_name(const xxemul *emulator, uint64_t address);
xxemul_status xxemul_elf_primary_start(xxemul *emulator);
int xxemul_elf_primary_quiet(const xxemul *emulator);
void xxemul_elf_primary_moved(xxemul *emulator);
xxemul_status xxemul_run_alone(xxemul *emulator, uint64_t instruction_limit, uint64_t *instructions_executed);
xxemul *xxemul_clone_machine(const xxemul *emulator);
void xxemul_forget_code(xxemul *emulator);
void xxemul_exchange_machines(xxemul *left, xxemul *right);
int xxemul_elf_primary_try_step(xxemul *emulator, xxemul_step_info *info, xxemul_status *status);
xxemul_status xxemul_elf_primary_after_step(xxemul *emulator, xxemul_status status);
const char *xxemul_elf_primary_error(const xxemul *emulator);
xxemul_image_format xxemul_macho_cpu_format(uint32_t cpu, uint32_t subtype);
xxemul *xxemul_load_macho(xxemul_image_format format, const uint8_t *image, size_t image_size, xx_io_device *io, xxemul_status *status);
int xxemul_load_com(xxemul *emulator, const uint8_t *image, size_t image_size, xx_io_device *io);
int xxemul_dos_is_ne_family_executable(const uint8_t *image, size_t image_size, size_t ne_offset);
int xxemul_load_msdos_exe(xxemul *emulator, const uint8_t *image, size_t image_size, xx_io_device *io, int fixed_base);
xxemul *xxemul_create_dos_at(xxemul_dos_format format, const void *image, size_t image_size, uint64_t image_base,
                             uint16_t conventional_kib, xxemul_status *status);

xxemul_status xxemul_msdos_interrupt(xxemul *emulator, uint8_t vector);
xxemul_status xxemul_bios_interrupt(xxemul *emulator, uint8_t vector);
/* INT 15h/AH=88h reports contiguous KiB from 1 MiB up to the AT's 16 MiB limit. */
static inline uint16_t xxemul_bios_extended_memory_kib(uint64_t memory_end)
{
    const uint64_t extended_start = 0x100000u;
    const uint64_t at_limit_kib = 0x3c00u;
    if (memory_end <= extended_start) return 0u;
    uint64_t available_kib = (memory_end - extended_start) / 1024u;
    return (uint16_t)(available_kib < at_limit_kib ? available_kib : at_limit_kib);
}
uint8_t xxemul_dos_keyboard_port_read(xxemul *emulator);
void xxemul_dos_keyboard_irq_enter(xxemul *emulator);
void xxemul_dos_keyboard_irq_chain(xxemul *emulator);
static inline int xxemul_video_is_text(uint8_t mode)
{
    return mode <= 0x03u || mode == 0x07u;
}
/* EGA/VGA 16-color modes sharing the four-plane memory model at A000h. */
static inline int xxemul_video_is_planar16(uint8_t mode)
{
    return mode == 0x0du || mode == 0x0eu || mode == 0x10u || mode == 0x12u;
}
/* CGA graphics modes: packed, interleaved pixels in regular RAM at B800h.
 * 04h/05h are 320x200 2bpp (4 colors); 06h is 640x200 1bpp (2 colors). */
static inline int xxemul_video_is_cga(uint8_t mode)
{
    return mode == 0x04u || mode == 0x05u || mode == 0x06u;
}
/* Character columns the BIOS reports for a mode (BDA 40:4A, INT 10h/AH=0Fh). */
static inline unsigned xxemul_video_text_columns(uint8_t mode)
{
    return mode <= 0x01u || mode == 0x04u || mode == 0x05u || mode == 0x0du || mode == 0x13u ? 40u : 80u;
}
static inline uint32_t xxemul_video_text_base(uint8_t mode)
{
    return mode == 0x07u ? 0xb0000u : 0xb8000u;
}
xxemul_status xxemul_dos_mouse_interrupt(xxemul *emulator);
void xxemul_dos_mouse_cursor(xxemul *emulator, xxemul_video_cursor *cursor);
/* Current guest wall clock as Unix seconds (UTC), per the clock mode. */
int64_t xxemul_guest_unixtime(const xxemul *emulator);
/* BIOS equipment word (INT 11h / BDA 40:10), including serial/parallel counts. */
uint16_t xxemul_equipment_word(const xxemul *emulator);
/* Game adapter at I/O port 201h. Returns nonzero when the port was handled. */
int xxemul_dos_gameport_in(xxemul *emulator, uint16_t port, uint8_t *value);
int xxemul_dos_gameport_out(xxemul *emulator, uint16_t port, uint8_t value);
int xxemul_dos_sb_in(xxemul *emulator, uint16_t port, uint8_t *value);
int xxemul_dos_sb_out(xxemul *emulator, uint16_t port, uint8_t value);
void xxemul_dos_sb_advance(xxemul *emulator, uint32_t clocks);
int xxemul_dos_opl_in(xxemul *emulator, uint16_t port, uint8_t *value);
int xxemul_dos_opl_out(xxemul *emulator, uint16_t port, uint8_t value);
void xxemul_dos_opl_advance(xxemul *emulator, uint32_t pit_clocks);
int xxemul_dos_cmos_in(xxemul *emulator, uint16_t port, uint8_t *out);
int xxemul_dos_cmos_out(xxemul *emulator, uint16_t port, uint8_t value);
void xxemul_dos_rtc_advance(xxemul *emulator, uint32_t pit_clocks);
/* 8250 UART at a COM base (3F8/2F8/3E8/2E8). Returns nonzero when handled. */
int xxemul_dos_uart_in(xxemul *emulator, uint16_t port, uint8_t *value);
int xxemul_dos_uart_out(xxemul *emulator, uint16_t port, uint8_t value);
/* Push one received byte into a COM port's receive FIFO. Returns 1 if stored. */
int xxemul_dos_serial_push(xxemul *emulator, unsigned index, uint8_t byte);
/* Pop one received byte from a COM port's FIFO. Returns 1 and the byte if any. */
int xxemul_dos_serial_pop(xxemul *emulator, unsigned index, uint8_t *byte);
/* Nonzero when a COM port mapped to IRQ4 (COM1/COM3) asserts its line. */
int xxemul_dos_uart_irq4_active(const xxemul *emulator);
/* Nonzero when a COM port mapped to IRQ3 (COM2/COM4) asserts its line. */
int xxemul_dos_uart_irq3_active(const xxemul *emulator);
xxemul_status xxemul_x86_dos_read_segment(xxemul *emulator, uint8_t segment, uint32_t offset, void *buffer, uint8_t size);
xxemul_status xxemul_x86_dos_write_segment(xxemul *emulator, uint8_t segment, uint32_t offset, const void *buffer, uint8_t size);
/* The DOS clock runs in parts of a PIT clock, so that a fast processor does several instructions in one. */
#define XXEMUL_DOS_CLOCK_ONE (UINT32_C(1) << 20)
static inline uint32_t xxemul_dos_clock_step(const xxemul *emulator)
{
    /* The normal DOS clock is deliberately coarse. A fast IRQ0 timer needs
     * a finer instruction clock so a typical ISR can return to the guest. */
    /* A protected-mode client takes IRQ0 through its DOS extender, which spends several hundred instructions
     * on each interrupt before and after the program's own handler (DOS/4GW: about 290, and 1300 when the
     * handler chains to the BIOS). Closer ticks than that never let the handler return, and the extender's
     * interrupt frames nest until its stack is gone. */
    const uint32_t instructions_per_irq = emulator->dos_dpmi_next_selector ? 4096u : 300u;
    const uint32_t reload = emulator->dos_pit0.reload;
    if (emulator->dos_clock_step) { /* xxemul_dos_set_speed() */
        uint32_t step = emulator->dos_dpmi_next_selector || (emulator->dos_cr0 & 1u) ? emulator->dos_clock_step_protected : emulator->dos_clock_step;
        if (emulator->dos_hlt_waiting) step = 16u * XXEMUL_DOS_CLOCK_ONE; /* nothing runs: no need for small steps */
        if (reload) {
            uint32_t limit = (uint32_t)(((uint64_t)reload << 20) / instructions_per_irq);
            if (limit < XXEMUL_DOS_CLOCK_ONE / 32u) limit = XXEMUL_DOS_CLOCK_ONE / 32u; /* 38 million instructions a second */
            if (step > limit) step = limit;
        }
        return step;
    }
    if (!reload) return emulator->dos_pit_clocks_per_instruction * XXEMUL_DOS_CLOCK_ONE;
    uint32_t limit = reload / instructions_per_irq;
    if (emulator->dos_pit_programmed_limit && limit > emulator->dos_pit_programmed_limit) limit = emulator->dos_pit_programmed_limit;
    if (!limit) limit = 1u;
    return (emulator->dos_pit_clocks_per_instruction < limit
        ? emulator->dos_pit_clocks_per_instruction : limit) * XXEMUL_DOS_CLOCK_ONE;
}
/* The PIT clocks the next instructions take; the part left over stays in dos_clock_part. */
static inline uint64_t xxemul_dos_clocks(const xxemul *emulator, uint64_t instructions)
{
    return (emulator->dos_clock_part + instructions * xxemul_dos_clock_step(emulator)) >> 20;
}
void xxemul_bios_advance_clock(xxemul *emulator);
int xxemul_dos_pit0_in(xxemul *emulator, uint16_t port, uint8_t *value);
int xxemul_dos_pit0_out(xxemul *emulator, uint16_t port, uint8_t value);
void xxemul_audio_push(xxemul *emulator, int16_t sample);
void xxemul_dos_audio_step(xxemul *emulator);
void xxemul_dos_audio_advance(xxemul *emulator, uint32_t clocks);
/* How many instructions (at most limit) can run before a device of the DOS
 * machine has something to do, and the clock step for that many at once. */
uint64_t xxemul_dos_quiet_instructions(const xxemul *emulator, uint64_t limit);
void xxemul_dos_advance_quiet(xxemul *emulator, uint64_t instructions);
uint64_t xxemul_dos_sb_sample_time(const xxemul_dos_sb *sb);
uint32_t xxemul_dos_rtc_period(const xxemul *emulator);
void xxemul_dos_audio_opl_written(xxemul *emulator);
int xxemul_dos_speaker_in(xxemul *emulator, uint16_t port, uint8_t *value);
void xxemul_dos_speaker_out(xxemul *emulator, uint16_t port, uint8_t value);
void xxemul_bios_initialize_timer(xxemul *emulator);
void xxemul_bios_initialize_vectors(xxemul *emulator);
int xxemul_bios_timer_is_default(const xxemul *emulator);
void xxemul_bios_service_timer(xxemul *emulator);
xxemul_status xxemul_dpmi_enter(xxemul *emulator);
xxemul_status xxemul_dpmi_interrupt(xxemul *emulator);
xxemul_status xxemul_dpmi_reflect_interrupt(xxemul *emulator, uint8_t vector);
int xxemul_dpmi_try_transition(xxemul *emulator, xxemul_step_info *info, xxemul_status *status);
int xxemul_dpmi_prepare(xxemul *emulator);
void xxemul_dpmi_release(xxemul *emulator);
unsigned xxemul_dos_files_depth(xxemul *emulator);
uint32_t xxemul_dos_physical(const xxemul *emulator, uint16_t segment, uint16_t offset);
/* The address of a guest buffer segment:offset, where segment comes from a guest register: a selector for a DPMI
 * client in protected mode (the "MS-DOS" extension translates INT 21h pointers), else a real-mode segment. */
void xxemul_dos_refresh_segments(xxemul *emulator, const uint16_t saved[6]);
uint32_t xxemul_dos_guest_address(xxemul *emulator, uint16_t segment, uint16_t offset);
int xxemul_dpmi_selector_base(xxemul *emulator, uint16_t selector, uint32_t *base);
xxemul_status xxemul_dpmi_dos_vector(xxemul *emulator, int setting);
void xxemul_video_clear(xxemul *emulator);
void xxemul_video_scroll_text(xxemul *emulator, uint16_t upper_left, uint16_t lower_right, unsigned lines, uint8_t attribute, int down);
void xxemul_video_putc(xxemul *emulator, uint8_t character);
void xxemul_video_putc_stream(xxemul *emulator, int stream, uint8_t character);
void xxemul_video_teletype(xxemul *emulator, int stream, uint8_t character, uint8_t color);
/* One character of INT 10h/AH=13h: only BEL, BS, LF and CR act as controls. */
void xxemul_video_write_char(xxemul *emulator, uint8_t character, uint8_t attribute);
/* The character and attribute at the cursor (INT 10h/AH=08h). */
uint8_t xxemul_video_read_char(xxemul *emulator, uint8_t *attribute);
void xxemul_video_cursor_load(xxemul *emulator);
void xxemul_video_cursor_store(xxemul *emulator);
xxemul_status xxemul_video_set_mode(xxemul *emulator, uint8_t mode);
void xxemul_dos_video_dimensions(const xxemul *emulator, unsigned *width, unsigned *height);
void xxemul_vga_reset_attribute_index(xxemul *emulator);
uint8_t xxemul_vga_status_in(xxemul *emulator);
void xxemul_vga_reset_attribute(xxemul *emulator);
void xxemul_vga_load_text_font(xxemul *emulator, unsigned block, unsigned first, unsigned count, unsigned height, const uint8_t *glyphs);
void xxemul_vga_set_display_start(xxemul *emulator, unsigned byte_offset);
xxemul_status xxemul_video_pixel(xxemul *emulator, unsigned x, unsigned y, uint8_t *color, int writing);
/* Draws one character cell at a text position in a graphics mode (INT 10h/AH=09h/0Ah). */
void xxemul_video_draw_char(xxemul *emulator, unsigned row, unsigned column, uint8_t character, uint8_t color);
/* Scrolls or clears a character-cell window of a 16-color planar mode (INT 10h/AH=06h/07h). */
void xxemul_video_scroll_graphics(xxemul *emulator, uint16_t upper_left, uint16_t lower_right, unsigned lines, uint8_t color, int down);
/* The graphics window goes to the planes, not to ordinary memory. */
int xxemul_vga_planar_active(const xxemul *emulator);
int xxemul_vga_planar_transfer(xxemul *emulator, uint32_t physical, void *buffer, size_t size, int writing);
uint64_t xxemul_vga_planar_load(xxemul_vga_planar *vga, size_t offset, uint8_t size);
void xxemul_vga_planar_store(xxemul_vga_planar *vga, size_t offset, uint64_t value, uint8_t size);
int xxemul_vga_port_in(xxemul *emulator, uint16_t port, uint8_t *value);
int xxemul_vga_port_out(xxemul *emulator, uint16_t port, uint8_t value);
/* Deliver guest console bytes to the stream callback; returns 0 when none. */
int xxemul_emit_output(xxemul *emulator, int stream, const void *bytes, size_t size);
void xxemul_dos_printer_byte(xxemul *emulator, uint8_t byte);

xxemul *xxemul_load_os2_lx(const uint8_t *image, size_t image_size, xx_io_device *io, xxemul_status *status);

/* Guest integers are little-endian: such hosts can copy them directly. */
#if defined(_MSC_VER) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define XXEMUL_LITTLE_ENDIAN_HOST 1
#else
#define XXEMUL_LITTLE_ENDIAN_HOST 0
#endif

/* Integer-sized guest copies become single moves; anything else is a normal copy. */
static inline void xxemul_copy_small(void *target, const void *source, size_t size)
{
    switch (size) {
        case 1u: memcpy(target, source, 1u); break;
        case 2u: memcpy(target, source, 2u); break;
        case 4u: memcpy(target, source, 4u); break;
        case 8u: memcpy(target, source, 8u); break;
        default: memcpy(target, source, size); break;
    }
}

/* For the few functions that a fast path calls for nearly every instruction. */
#if defined(_MSC_VER)
#define XXEMUL_ALWAYS_INLINE __forceinline
#elif defined(__GNUC__)
#define XXEMUL_ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define XXEMUL_ALWAYS_INLINE inline
#endif
static XXEMUL_ALWAYS_INLINE uint64_t xxemul_mask_for_size(uint8_t size)
{
    if (size >= 8u) {
        return UINT64_MAX;
    }
    if (size == 0u) {
        return UINT64_C(0);
    }
    return (UINT64_C(1) << (size * 8u)) - UINT64_C(1);
}
uint64_t xxemul_sign_extend(uint64_t value, uint8_t size);
xxemul_status xxemul_load_integer(xxemul *emulator, uint64_t address, uint8_t size, uint64_t *value);
xxemul_status xxemul_store_integer(xxemul *emulator, uint64_t address, uint8_t size, uint64_t value);

xxemul_status xxemul_x86_step(xxemul *emulator, xxemul_step_info *info);
/* Runs ordinary instructions of a Windows guest; returns how many (0: use xxemul_step()). */
uint64_t xxemul_x86_run_fast(xxemul *emulator, uint64_t limit);
uint64_t xxemul_x86_run_fast_native(xxemul *emulator, uint64_t limit);
uint64_t xxemul_x86_run_fast_dos(xxemul *emulator, uint64_t limit);
uint64_t xxemul_arm64_run_fast(xxemul *emulator, uint64_t limit);
uint64_t xxemul_mips_run_fast(xxemul *emulator, uint64_t limit);
uint64_t xxemul_mips64_run_fast(xxemul *emulator, uint64_t limit);
uint64_t xxemul_ppc_run_fast(xxemul *emulator, uint64_t limit);
uint64_t xxemul_riscv_run_fast(xxemul *emulator, uint64_t limit);
uint64_t xxemul_sparc_run_fast(xxemul *emulator, uint64_t limit);
xxemul_status xxemul_x86_load_segment(xxemul *emulator, uint8_t segment_index, uint16_t selector);
int xxemul_x87_read_double(const xxemul *emulator, unsigned index, double *value);
uint64_t xxemul_x87_sqrt_double(uint64_t bits, uint16_t control, uint16_t *status);
void xxemul_x87_push_extended(xxemul *emulator, uint64_t significand, unsigned se);
void xxemul_x87_write_double(xxemul *emulator, double value, int replace_pair);
/* Pop ST(0) truncated to 64 bits, from all 80 bits of the register. */
xxemul_status xxemul_x87_pop_truncated(xxemul *emulator, uint64_t *value);
void xxemul_x86_reset_x87(xxemul *emulator);
xxemul_status xxemul_x86_dispatch_pending_page_fault(xxemul *emulator, xxemul_step_info *info, uint64_t fault_ip);
int xxemul_dpmi_wants_exception(const xxemul *emulator, uint32_t fault);
uint16_t xxemul_dpmi_segment_selector(xxemul *emulator, uint16_t segment);
int xxemul_dpmi_selector_segment(xxemul *emulator, uint16_t selector, uint16_t *segment);
int xxemul_dpmi_client_active(const xxemul *emulator);
xxemul_status xxemul_dpmi_dispatch_exception(xxemul *emulator, uint32_t fault, xxemul_step_info *info);
void xxemul_dos_store_video_switches(xxemul *emulator);
int xxemul_x86_dos_irq_ready(const xxemul *emulator);
xxemul_status xxemul_x86_dos_dispatch_irqs(xxemul *emulator, xxemul_step_info *info, int completed, int *entered);
size_t xxemul_x86_format_current(xxemul *emulator, char *buffer, size_t buffer_size);

xxemul_status xxemul_arm_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_arm_format_current(xxemul *emulator, char *buffer, size_t buffer_size);

xxemul_m68k_state *xxemul_m68k_regs(xxemul *emulator);
xxemul_status xxemul_m68k_step(xxemul *emulator, xxemul_step_info *info);
uint64_t xxemul_m68k_run_fast(xxemul *emulator, uint64_t limit);
/* Enter the handler of an accepted interrupt. */
xxemul_status xxemul_m68k_interrupt(xxemul *emulator, unsigned level, unsigned vector);
size_t xxemul_m68k_format_current(xxemul *emulator, char *buffer, size_t buffer_size);

xxemul_status xxemul_mips_step(xxemul *emulator, xxemul_step_info *info);
size_t xxemul_mips_format_current(xxemul *emulator, char *buffer, size_t buffer_size);
xxemul_status xxemul_mips64_step(xxemul *emulator, xxemul_step_info *info);
typedef void (*xxemul_console_echo)(void *context, const uint8_t *bytes, size_t size);
/* The first half of the read below: typed keys go into the line and are shown. */
void xxemul_console_edit(xxemul *emulator, size_t size, const char *newline, int raw, xxemul_console_echo echo, void *context);
/* Read from the keyboard of a terminal guest: a line ending in newline (or, raw,
 * whatever has been typed). OK with *count 0 is end of file. INPUT_REQUIRED
 * leaves everything as it was; the guest's read has to be repeated. */
xxemul_status xxemul_console_read(xxemul *emulator, uint8_t *bytes, size_t size, const char *newline, int raw,
                                  xxemul_console_echo echo, void *context, size_t *count);
int xxemul_console_interactive(const xxemul *emulator);
size_t xxemul_mips64_format_current(xxemul *emulator, char *buffer, size_t buffer_size);

/* Real-mode DOS/BIOS services return 16-bit values: only the low word of the
 * register changes, bits 16-63 (e.g. EAX's upper half) are preserved. */
static inline void xxemul_x86_set_reg16(xxemul *emulator, unsigned reg, uint64_t value)
{
    emulator->x86.gpr[reg] = (emulator->x86.gpr[reg] & ~UINT64_C(0xffff)) | (uint16_t)value;
}

#endif
