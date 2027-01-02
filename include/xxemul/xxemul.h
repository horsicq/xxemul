/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_XXEMUL_H
#define XXEMUL_XXEMUL_H

#include <xxemul/xxemul_config.h>

#include <stddef.h>
#include <stdint.h>

#include "xxemul_ppc_state.h"
#include "xxemul_spu_state.h"
#include "xxemul_riscv_state.h"
#include "xxemul_sparc_state.h"
#include "xxemul_mos65xx_state.h"
#include "xxemul_z80_state.h"
#include "xxemul_m680x_state.h"

#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(XXEMUL_STATIC)
#define XXEMUL_API
#elif defined(XXEMUL_BUILDING_LIBRARY)
#define XXEMUL_API __declspec(dllexport)
#else
#define XXEMUL_API __declspec(dllimport)
#endif
#else
#define XXEMUL_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xxemul xxemul;

typedef uint32_t xxemul_arch;
#define XXEMUL_ARCH_X86 UINT32_C(1)
#define XXEMUL_ARCH_ARM UINT32_C(2)
#define XXEMUL_ARCH_MIPS UINT32_C(3)
#define XXEMUL_ARCH_M68K UINT32_C(4)
#define XXEMUL_ARCH_PPC UINT32_C(5)
#define XXEMUL_ARCH_SPU UINT32_C(6)
#define XXEMUL_ARCH_MOS65XX UINT32_C(7)
#define XXEMUL_ARCH_Z80 UINT32_C(8)
#define XXEMUL_ARCH_M680X UINT32_C(9)
#define XXEMUL_ARCH_IA64 UINT32_C(10)
#define XXEMUL_ARCH_RISCV UINT32_C(11)
#define XXEMUL_ARCH_SPARC UINT32_C(12)

typedef uint32_t xxemul_mode;
#define XXEMUL_MODE_X86_16 UINT32_C(16)
#define XXEMUL_MODE_X86_32 UINT32_C(32)
#define XXEMUL_MODE_X86_64 UINT32_C(64)
#define XXEMUL_MODE_ARM_A32 UINT32_C(0x101)
#define XXEMUL_MODE_ARM_T32 UINT32_C(0x102)
#define XXEMUL_MODE_ARM_A64 UINT32_C(0x103)
#define XXEMUL_MODE_MIPS32 UINT32_C(0x201)
#define XXEMUL_MODE_MIPS32_LE XXEMUL_MODE_MIPS32
#define XXEMUL_MODE_MIPS32_BE UINT32_C(0x202)
#define XXEMUL_MODE_MIPS64 UINT32_C(0x203)
#define XXEMUL_MODE_MIPS64_LE XXEMUL_MODE_MIPS64
#define XXEMUL_MODE_MIPS64_BE UINT32_C(0x204)
#define XXEMUL_MODE_M68K_68000 UINT32_C(0x301)
#define XXEMUL_MODE_M68K XXEMUL_MODE_M68K_68000
#define XXEMUL_MODE_PPC32_BE UINT32_C(0x401)
#define XXEMUL_MODE_PPC32_LE UINT32_C(0x402)
#define XXEMUL_MODE_PPC64_BE UINT32_C(0x403)
#define XXEMUL_MODE_PPC64_LE UINT32_C(0x404)
#define XXEMUL_MODE_PPC32_VLE UINT32_C(0x405)
#define XXEMUL_MODE_SPU_32 UINT32_C(0x501)
#define XXEMUL_MODE_MOS65XX_16 UINT32_C(0x601)
#define XXEMUL_MODE_MOS65XX_24 UINT32_C(0x602)
#define XXEMUL_MODE_Z80_16 UINT32_C(0x701)
#define XXEMUL_MODE_Z80_24 UINT32_C(0x702)
#define XXEMUL_MODE_M680X_16 UINT32_C(0x801)
#define XXEMUL_MODE_IA64 UINT32_C(0x901)
#define XXEMUL_MODE_RISCV32 UINT32_C(0xa01)
#define XXEMUL_MODE_RISCV64 UINT32_C(0xa02)
#define XXEMUL_MODE_SPARC32 UINT32_C(0xb01)
#define XXEMUL_MODE_SPARC64 UINT32_C(0xb02)

/* Minimal IA-64 state. gr[32..127] are the bounded physical stacked-register
 * backing; logical r32 starts at gr[32+rse_base]. Register-stack spilling,
 * rotation and NaT are not implemented. ip encodes bundle address and slot. */
typedef struct xxemul_ia64_state {
    uint64_t gr[128], predicates, ip;
    uint64_t pfs, br[8];
    uint8_t rse_sof, rse_sol, rse_base;
} xxemul_ia64_state;

typedef uint32_t xxemul_status;
#define XXEMUL_STATUS_OK UINT32_C(0)
#define XXEMUL_STATUS_HALTED UINT32_C(1)
#define XXEMUL_STATUS_LIMIT_REACHED UINT32_C(2)
#define XXEMUL_STATUS_INVALID_ARGUMENT UINT32_C(3)
#define XXEMUL_STATUS_OUT_OF_MEMORY UINT32_C(4)
#define XXEMUL_STATUS_ADDRESS_FAULT UINT32_C(5)
#define XXEMUL_STATUS_DECODE_ERROR UINT32_C(6)
#define XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION UINT32_C(7)
#define XXEMUL_STATUS_IO_ERROR UINT32_C(8)
#define XXEMUL_STATUS_INVALID_IMAGE UINT32_C(9)
#define XXEMUL_STATUS_INPUT_REQUIRED UINT32_C(10)
#define XXEMUL_STATUS_UNSUPPORTED_IMAGE UINT32_C(11)
/** A guest debug trap (including M68K ILLEGAL) executed while debug traps
 * are enabled. The instruction pointer is already past the instruction. */
#define XXEMUL_STATUS_BREAKPOINT UINT32_C(12)
#define XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE UINT32_C(13)
#define XXEMUL_STATUS_ALREADY_EXISTS UINT32_C(14)
#define XXEMUL_STATUS_INVALID_PATH_ENCODING UINT32_C(15)

#define XXEMUL_DISPLAY_WIDTH 640u
#define XXEMUL_DISPLAY_HEIGHT 480u

typedef uint32_t xxemul_dos_format;
#define XXEMUL_DOS_COM UINT32_C(1)
#define XXEMUL_DOS_MZ UINT32_C(2)
/* An MZ program loaded by MS-DOS rules: like DOS, the loader ignores the header's new-executable offset, so
 * the real-mode program of a bound (Family API), extender or Windows/OS/2 file runs. XXEMUL_DOS_MZ refuses
 * a PE or plain NE file instead, for callers that choose the personality from the image. EXEC inside the
 * emulated DOS follows the same rules as the process. */
#define XXEMUL_DOS_EXE UINT32_C(3)

typedef uint32_t xxemul_image_format;
#define XXEMUL_IMAGE_COM UINT32_C(1)
#define XXEMUL_IMAGE_MZ UINT32_C(2)
#define XXEMUL_IMAGE_PE32 UINT32_C(3)
#define XXEMUL_IMAGE_PE64 UINT32_C(4)
#define XXEMUL_IMAGE_ELF32 UINT32_C(5)
#define XXEMUL_IMAGE_ELF64 UINT32_C(6)
#define XXEMUL_IMAGE_MACHO32 UINT32_C(7)
#define XXEMUL_IMAGE_MACHO64 UINT32_C(8)
#define XXEMUL_IMAGE_AMIGA_HUNK UINT32_C(9)
#define XXEMUL_IMAGE_OS2_LX UINT32_C(10)
#define XXEMUL_IMAGE_WINDOWS_NE UINT32_C(11)
#define XXEMUL_IMAGE_DOS_EXE UINT32_C(12) /* XXEMUL_DOS_EXE: MZ by MS-DOS rules; xxemul_start_process takes XXEMUL_IMAGE_MZ */
#define XXEMUL_IMAGE_ATARI_PRG UINT32_C(13)
#define XXEMUL_IMAGE_CBM_PRG UINT32_C(14) /* Standalone MOS 6502, LE load address, optional single SYS line. */
#define XXEMUL_IMAGE_S19_6800 UINT32_C(15)
#define XXEMUL_IMAGE_S19_6809 UINT32_C(16)
/* Explicit Mach-O CPU selection, for thin and universal executables. */
#define XXEMUL_IMAGE_MACHO_I386 UINT32_C(17)
#define XXEMUL_IMAGE_MACHO_ARM UINT32_C(18)
#define XXEMUL_IMAGE_MACHO_X64 UINT32_C(19)
#define XXEMUL_IMAGE_MACHO_ARM64 UINT32_C(20)
#define XXEMUL_IMAGE_MACHO_ARM64E UINT32_C(21)

enum {
    XXEMUL_X86_ES = 0,
    XXEMUL_X86_CS,
    XXEMUL_X86_SS,
    XXEMUL_X86_DS,
    XXEMUL_X86_FS,
    XXEMUL_X86_GS,
    XXEMUL_X86_SEGMENT_COUNT
};

enum {
    XXEMUL_X86_RAX = 0,
    XXEMUL_X86_RCX,
    XXEMUL_X86_RDX,
    XXEMUL_X86_RBX,
    XXEMUL_X86_RSP,
    XXEMUL_X86_RBP,
    XXEMUL_X86_RSI,
    XXEMUL_X86_RDI,
    XXEMUL_X86_R8,
    XXEMUL_X86_R9,
    XXEMUL_X86_R10,
    XXEMUL_X86_R11,
    XXEMUL_X86_R12,
    XXEMUL_X86_R13,
    XXEMUL_X86_R14,
    XXEMUL_X86_R15,
    XXEMUL_X86_GPR_COUNT
};

typedef struct xxemul_x86_state {
    uint64_t gpr[XXEMUL_X86_GPR_COUNT];
    uint64_t ip;
    uint64_t flags;
    uint16_t segment[XXEMUL_X86_SEGMENT_COUNT];
    uint8_t xmm[16][16];
    union {
        uint8_t ymm_hi[16][16];
        uint64_t ymm_hi_alignment[32];
    };
} xxemul_x86_state;

#define XXEMUL_ARM_GPR_COUNT 31u

typedef struct xxemul_arm_state {
    uint64_t gpr[XXEMUL_ARM_GPR_COUNT];
    uint64_t sp;
    uint64_t pc;
    uint32_t pstate;
    uint32_t reserved;
    uint8_t v[32][16];
    uint32_t fpcr;
    uint32_t fpsr;
} xxemul_arm_state;

#define XXEMUL_MIPS_GPR_COUNT 32u

/* Standard MIPS32 registers. Register zero always reads zero. The mode
 * selects little/big endian memory order; both modes use the o32 ABI. */
typedef struct xxemul_mips_state {
    uint32_t gpr[XXEMUL_MIPS_GPR_COUNT];
    uint32_t pc;
    uint32_t hi;
    uint32_t lo;
} xxemul_mips_state;

/* Separate n64 state preserves the existing MIPS32 public structure ABI.
 * PC, integer registers and HI/LO retain all 64 bits in either byte order. */
typedef struct xxemul_mips64_state {
    uint64_t gpr[XXEMUL_MIPS_GPR_COUNT];
    uint64_t pc;
    uint64_t hi;
    uint64_t lo;
} xxemul_mips64_state;

#define XXEMUL_M68K_SR_C UINT16_C(0x0001)
#define XXEMUL_M68K_SR_V UINT16_C(0x0002)
#define XXEMUL_M68K_SR_Z UINT16_C(0x0004)
#define XXEMUL_M68K_SR_N UINT16_C(0x0008)
#define XXEMUL_M68K_SR_X UINT16_C(0x0010)
#define XXEMUL_M68K_SR_IPL_MASK UINT16_C(0x0700)
#define XXEMUL_M68K_SR_S UINT16_C(0x2000)
#define XXEMUL_M68K_SR_T UINT16_C(0x8000)

/* Plain MC68000: big-endian data and instructions, even PC and word/long
 * accesses. A7 is the active stack; usp/ssp mirror it when their bank is
 * active and retain the inactive bank otherwise. Reserved SR bits read zero. */
typedef struct xxemul_m68k_state {
    uint32_t d[8];
    uint32_t a[8];
    uint32_t usp;
    uint32_t ssp;
    uint32_t pc;
    uint16_t sr;
    uint16_t reserved;
} xxemul_m68k_state;

/**
 * Configuration for the initial flat-region backend.
 *
 * The emulator owns a zero-filled region_size-byte copy, places code_size
 * bytes at its beginning and starts at entry_address. Stack initialization
 * follows the architecture, including fixed stack pages on early processors.
 * M68K requires a region fitting in 32 bits and an even entry address; A7
 * starts at the even-aligned region end (modulo 2^32), in user mode (SR=0).
 */
typedef struct xxemul_config {
    xxemul_arch arch;
    xxemul_mode mode;
    uint64_t region_address;
    uint64_t entry_address;
    const void *code;
    size_t code_size;
    size_t region_size;
} xxemul_config;

typedef struct xxemul_step_info {
    uint64_t address;
    uint64_t next_address;
    uint32_t size;
    uint32_t instruction_id;
} xxemul_step_info;

/** The virtual hardware a guest sees when it probes the machine: the display
 * adapter, installed memory and fixed disks. It is a universal profile shared
 * by every backend; the DOS personality is the first consumer (it answers
 * INT 10h display-combination and EGA/VGA info, INT 13h fixed-disk detection,
 * the BIOS data area hard-disk count, and INT 15h extended-memory queries).
 * A fresh emulator starts with xxemul_machine_profile_default(): a VGA display,
 * 640 KiB conventional memory, a block of extended memory, and one fixed disk,
 * so ordinary programs that demand "a graphics card", "a hard disk" or more RAM
 * are satisfied. Memory figures are advisory: a backend never reports more
 * usable memory than it actually backs. */
typedef enum xxemul_video_adapter {
    XXEMUL_VIDEO_ADAPTER_MDA,
    XXEMUL_VIDEO_ADAPTER_CGA,
    XXEMUL_VIDEO_ADAPTER_EGA,
    XXEMUL_VIDEO_ADAPTER_VGA
} xxemul_video_adapter;

typedef struct xxemul_machine_profile {
    xxemul_video_adapter video_adapter; /* Reported display adapter. */
    uint16_t conventional_kib;          /* Base memory below 640 KiB, in KiB. */
    uint32_t extended_kib;              /* Advisory memory above 1 MiB, in KiB. */
    uint8_t fixed_disk_count;          /* INT 13h/BDA hard disks (drives 80h+). */
    uint16_t fixed_disk_mib;           /* Advisory size of each fixed disk, in MiB. */
} xxemul_machine_profile;

/** Fill in the default capable-PC profile (VGA, 640 KiB base, 15 MiB extended,
 * one ~504 MiB fixed disk). */
XXEMUL_API void xxemul_machine_profile_default(xxemul_machine_profile *profile);
/** Replace the machine profile. A NULL profile restores the default. Call it
 * before the guest probes its hardware; take effect is immediate for queries,
 * and the DOS BIOS data area is refreshed on the next program load. */
XXEMUL_API xxemul_status xxemul_set_machine_profile(xxemul *emulator, const xxemul_machine_profile *profile);
/** Read the current machine profile. */
XXEMUL_API xxemul_status xxemul_get_machine_profile(const xxemul *emulator, xxemul_machine_profile *profile);

/** The guest's wall clock. A universal, backend-shared notion of the date and
 * time the guest reads from its real-time clock and timer services. The
 * default follows the host clock, so a guest sees the real date and time. Set
 * it to pin the guest to a chosen moment: VIRTUAL advances from that moment by
 * the guest's own timer ticks (deterministic given a fixed epoch and the same
 * execution), FROZEN holds it still. The DOS personality is the first consumer
 * (INT 21h get-date/get-time, INT 1Ah real-time clock). */
typedef enum xxemul_clock_mode {
    XXEMUL_CLOCK_HOST = 0,   /* Track the host wall clock (default). */
    XXEMUL_CLOCK_VIRTUAL = 1, /* epoch + elapsed guest timer ticks. */
    XXEMUL_CLOCK_FROZEN = 2   /* Hold at epoch. */
} xxemul_clock_mode;

/** Set the guest clock. For VIRTUAL and FROZEN, epoch_unix is the guest time
 * (seconds since 1970-01-01 UTC) at the moment of the call; VIRTUAL then
 * advances it by the guest's timer. epoch_unix is ignored for HOST. */
XXEMUL_API xxemul_status xxemul_set_clock(xxemul *emulator, int64_t epoch_unix, xxemul_clock_mode mode);
/** Read the guest clock: its mode and the current guest time in epoch_unix. */
XXEMUL_API xxemul_status xxemul_get_clock(const xxemul *emulator, int64_t *epoch_unix, xxemul_clock_mode *mode);

/** The guest's volume identity: a universal, backend-shared description of the
 * disk a guest sees — its serial number, label, filesystem name, and
 * optionally a fixed capacity and free space. The default gives a stable
 * serial and label; capacity stays 0, meaning the guest's real mounted drive
 * reports its own size. Set total_bytes (and free_bytes) to report a fixed,
 * ample disk instead, answering "not enough disk space". The DOS personality
 * is the first consumer (INT 21h get-free-space and get-serial). */
typedef struct xxemul_volume {
    uint32_t serial;       /* 32-bit volume serial number. */
    char label[12];        /* Up to 11 chars + NUL; empty means no label. */
    char filesystem[9];    /* Filesystem name, e.g. "FAT16". */
    uint64_t total_bytes;  /* 0 = report the real mounted size; else a fixed capacity. */
    uint64_t free_bytes;   /* Free space when total_bytes is set. */
} xxemul_volume;

/** Fill in the default volume (stable serial and label, real capacity). */
XXEMUL_API void xxemul_volume_default(xxemul_volume *volume);
/** Set the guest volume identity; NULL restores the default. */
XXEMUL_API xxemul_status xxemul_set_volume(xxemul *emulator, const xxemul_volume *volume);
/** Read the guest volume identity. */
XXEMUL_API xxemul_status xxemul_get_volume(const xxemul *emulator, xxemul_volume *volume);

/** The guest's serial (COM) and parallel (LPT) ports: a universal,
 * backend-shared count of how many of each the guest detects (equipment word,
 * BIOS data area, INT 14h/INT 17h). The default is one of each. */
XXEMUL_API xxemul_status xxemul_set_ports(xxemul *emulator, unsigned serial_count, unsigned parallel_count);
/** Read the serial/parallel port counts. */
XXEMUL_API xxemul_status xxemul_get_ports(const xxemul *emulator, unsigned *serial_count, unsigned *parallel_count);
/** Echo COM / LPT output bytes to the guest's stdout stream (off by default).
 * A convenience sink so printed or transmitted bytes are visible; a host that
 * wants its own routing can read them another way. */
XXEMUL_API xxemul_status xxemul_set_port_echo(xxemul *emulator, int serial_to_stdout, int parallel_to_stdout);
/** Feed received bytes into a COM port (read back via INT 14h AH=2 or the UART
 * receive register). Returns how many bytes were accepted into the FIFO. */
XXEMUL_API unsigned xxemul_serial_input(xxemul *emulator, unsigned port, const void *bytes, size_t count);

/* Raise receiver line-status errors on a COM port's UART, for a receive source
 * that detects them. flags are LSR error bits: 0x02 overrun, 0x04 parity,
 * 0x08 framing, 0x10 break. When the port's line-status interrupt is enabled
 * (IER bit 2) this asserts its IRQ; the guest clears it by reading the LSR. */
XXEMUL_API void xxemul_serial_line_status(xxemul *emulator, unsigned port, unsigned flags);

/* Drain up to max bytes from a COM port's receive FIFO into bytes; returns the
 * count taken. Backs ReadFile on a Win32 comm handle and INT 14h receive. */
XXEMUL_API size_t xxemul_serial_read(xxemul *emulator, unsigned port, void *bytes, size_t max);

/* Bytes waiting in a COM port's receive FIFO (COMSTAT cbInQue). */
XXEMUL_API unsigned xxemul_serial_rx_count(const xxemul *emulator, unsigned port);

/* A COM port's latched LSR line errors (0x02 OE, 0x04 PE, 0x08 FE, 0x10 BI)
 * without clearing them (for WaitCommEvent, which does not consume them). */
XXEMUL_API unsigned xxemul_serial_line_errors(const xxemul *emulator, unsigned port);

/* Return a COM port's latched LSR line errors (0x02 OE, 0x04 PE, 0x08 FE,
 * 0x10 BI) and clear them, as a LSR read or ClearCommError does. */
XXEMUL_API unsigned xxemul_serial_take_line_errors(xxemul *emulator, unsigned port);

/* A COM port's modem-status register (bits 4-7 CTS/DSR/RI/DCD levels). */
XXEMUL_API unsigned xxemul_serial_modem_status(const xxemul *emulator, unsigned port);

/* A COM port's current modem output lines, from the guest's MCR
 * (DTR 0x01, RTS 0x02, OUT1 0x04, OUT2 0x08) — what the guest is driving,
 * so a frontend or remote end can honor the handshake. */
XXEMUL_API unsigned xxemul_serial_modem_output(const xxemul *emulator, unsigned port);

/* A COM port's programmed baud rate (115200 / divisor from DLL/DLM), or 0
 * when the divisor is unset. Lets a frontend match the guest's line speed. */
XXEMUL_API unsigned xxemul_serial_baud(const xxemul *emulator, unsigned port);

/* Feed a COM port's external modem input lines (levels in bits 4-7:
 * CTS 0x10, DSR 0x20, RI 0x40, DCD 0x80). Latches the change (delta) bits and,
 * when the modem-status interrupt is enabled, raises it. Makes the lines visible
 * to MSR reads even outside loopback. This is the frontend's way to drive the
 * modem handshake lines a guest sees. */
XXEMUL_API void xxemul_serial_modem_input(xxemul *emulator, unsigned port, unsigned levels);

/* Transmit bytes from a COM port; echoes to stdout when serial echo is on. */
XXEMUL_API void xxemul_serial_transmit(xxemul *emulator, unsigned port, const void *bytes, size_t count);

/* Capture LPT/printer (INT 17h and STDPRN) output to a file. The file is opened
 * for binary writing (truncating); pass NULL to stop capturing and close it.
 * Returns 0 on success, non-zero if the path could not be opened. While a file
 * is set, printer bytes go to it instead of the stdout echo. */
XXEMUL_API int xxemul_set_printer_file(xxemul *emulator, const char *path);

/** Receives bytes written through DOS or BIOS teletype output. */
typedef void (*xxemul_dos_output_callback)(void *context, uint8_t byte);

XXEMUL_API xxemul *xxemul_create(const xxemul_config *config, xxemul_status *status);
/** Create a flat-memory emulator bound to a cdisasm CPU ID. Zero arch and mode
 * select the family and its default execution mode for that CPU. */
XXEMUL_API xxemul *xxemul_create_cpu(const xxemul_config *config, uint32_t cpu_id, xxemul_status *status);
XXEMUL_API uint32_t xxemul_get_cpu(const xxemul *emulator);

/** One selectable CPU model for a family: its cdisasm CPU id and a display name. */
typedef struct xxemul_cpu_info {
    uint32_t cpu_id;    /* cdisasm_cpu_id, usable with xxemul_create_cpu. */
    const char *name;   /* Human-readable model name (borrowed, static). */
} xxemul_cpu_info;

/** List the CPU models this build can emulate for an architecture, most
 *  historically relevant first (the first entry is a good default). Sets *list
 *  to a borrowed static array valid for the program's lifetime and returns its
 *  length; returns 0 with *list = NULL for an unknown or disabled architecture.
 *  The CPU ids come from cdisasm and are accepted by xxemul_create_cpu. */
XXEMUL_API size_t xxemul_cpu_catalog(xxemul_arch arch, const xxemul_cpu_info **list);

/** Display name for a cdisasm CPU id that appears in a catalog, else NULL. */
XXEMUL_API const char *xxemul_cpu_name(uint32_t cpu_id);

/** Switch an existing emulator to another CPU model of its own architecture
 *  (a cpu_id from xxemul_cpu_catalog(xxemul_get_arch(emulator))). Meant for an
 *  emulator created from an image, before the guest runs: the model selects
 *  which instructions decode. Returns INVALID_ARGUMENT, leaving the emulator
 *  unchanged, when the model belongs to another family or cannot run the
 *  emulator's current execution mode (an 8086 in a 64-bit process). */
XXEMUL_API xxemul_status xxemul_set_cpu(xxemul *emulator, uint32_t cpu_id);
XXEMUL_API xxemul_status xxemul_get_ia64_state(const xxemul *emulator, xxemul_ia64_state *state);
XXEMUL_API xxemul_status xxemul_set_ia64_state(xxemul *emulator, const xxemul_ia64_state *state);
/** All CPU profiles enable their available undocumented opcodes by default.
 * Pass zero to disable them for formatting and execution, or nonzero to enable.
 * Both settings succeed on profiles with no separate undocumented opcode set. */
XXEMUL_API xxemul_status xxemul_set_undocumented_opcodes(xxemul *emulator, int enabled);

/** Loads an explicitly selected executable format into owned memory. */
XXEMUL_API xxemul *xxemul_create_image(xxemul_image_format format, const void *image, size_t image_size, xxemul_status *status);
XXEMUL_API xxemul *xxemul_create_image_file(xxemul_image_format format, const char *path, xxemul_status *status);
/** Load a supported image at an explicit address. image_base == 0 preserves
 * the existing loader behavior (PE preferred base; DOS PSP segment 0x814
 * and first program/module byte at physical address 0x8240).
 * A nonzero PE32/PE64 base applies relocations before execution and requires
 * a complete, valid relocation table. Supported
 * entries are HIGH/LOW, HIGHLOW (PE32), and DIR64 (PE64); other types are
 * rejected. The mapped header retains its preferred ImageBase;
 * xxemul_get_region_address() reports the actual PE load address.
 * For COM, image_base names program byte zero (PSP:0100); for MZ it names
 * module byte zero after the file header. DOS bases must be paragraph
 * aligned, >=0x8240 and <0xa0000; COM additionally requires <=0x90100 so
 * its stack fits below video memory. PSP = (image_base >> 4) - 0x10, set
 * before DOS kernel initialization. MZ body, allocation and stack bounds
 * must fit conventional RAM. DOS region_address remains zero because its
 * memory region represents physical memory, including the PSP and kernel.
 * Amiga Hunk bases name the first segment's size word (entry is base + 8).
 * Zero selects 0x00200000; explicit bases must be longword-aligned and >=
 * 0x20000. The zero-based flat map, including runtime arenas, is capped at
 * 256 MiB. LoadSeg links are BPTRs to the following segment's link word. */
XXEMUL_API xxemul *xxemul_create_image_at(xxemul_image_format format, const void *image, size_t image_size, uint64_t image_base, xxemul_status *status);
XXEMUL_API xxemul *xxemul_create_image_file_at(xxemul_image_format format, const char *path, uint64_t image_base, xxemul_status *status);
/** Explicit DOS format; COM has no signature and is never auto-detected.
 * Uses default PSP 0x814 and program/module address 0x8240. Select another
 * DOS address through xxemul_create_image_at instead. */
XXEMUL_API xxemul *xxemul_create_dos(xxemul_dos_format format, const void *image, size_t image_size, xxemul_status *status);
/** Reads a COM or MZ file through xxfclib's file device. */
XXEMUL_API xxemul *xxemul_create_dos_file(xxemul_dos_format format, const char *path, xxemul_status *status);
/** Reads a COM or MZ file at a chosen load address with a chosen conventional-memory
 * size (conventional_kib in KiB; 0 keeps the 640 KiB default). */
XXEMUL_API xxemul *xxemul_create_dos_file_at(xxemul_dos_format format, const char *path, uint64_t image_base,
                                             uint16_t conventional_kib, xxemul_status *status);
/** Initialize guest OS services for a loaded PE, ELF, DOS, Amiga Hunk, or ARM64/arm64e Mach-O image.
 * argv includes argv[0]; host file access is confined to working_directory.
 * Amiga Hunk starts a CLI process with an 8 KiB stack, newline-terminated
 * arguments at A0/D0, modeled Exec/DOS libraries and full-width exit codes.
 * ELF OSABI 9 selects FreeBSD services for i386, amd64, ARM EABI5 and
 * AArch64. Both static ET_EXEC and self-contained DF_1_PIE programs are
 * supported. FreeBSD interpreters, dependencies and legacy branding fail.
 * NetBSD (10 and 11) and OpenBSD (7.8 and 8.0) programs for i386 and amd64 are known by their note or by
 * their dynamic linker, which xxemul_linux_set_root supplies.
 * Linux programs for x86, x86-64, ARM and AArch64 may be dynamically linked, too: their linker
 * (/lib/ld-*) comes from the same folder. They can start other programs.
 * Mach-O starts at LC_MAIN with modeled Darwin libc/stdio/libc++ imports and
 * guest instruction execution. Its bounded filesystem bridge uses working_directory;
 * it does not run dyld, arbitrary host libraries, or host subprocesses. */
XXEMUL_API xxemul_status xxemul_start_process(xxemul *emulator, xxemul_image_format format, const char *program_path, const char *working_directory, int argc,
                                              const char *const *argv);

/* Expose an existing trusted host directory as a writable DOS drive D through
 * Z. Call after starting the DOS process, between guest instructions. Drive
 * letters are case-insensitive, and an existing mapping cannot be replaced.
 * DOS C: uses the explicit working directory or the program's directory when
 * working_directory is NULL or empty. Mappings last for the DOS session. */
/* Attach an existing, writable raw floppy image to guest drive A or B. */
XXEMUL_API xxemul_status xxemul_dos_mount_floppy(xxemul *emulator, char drive, const char *path);
XXEMUL_API xxemul_status xxemul_dos_mount_drive(xxemul *emulator, char drive, const char *host_directory);
/* Mount a FAT12/16/32 disk image as `drive` (A..Z) with file-level access. */
XXEMUL_API xxemul_status xxemul_dos_mount_image(xxemul *emulator, char drive, const char *image_path, int writable);
/** Set one explicit guest variable after process start. The name must be
 * nonempty and contain no '='; an empty value is allowed. Does not read the
 * host environment. Supported for Windows and the initial DOS process. */
XXEMUL_API xxemul_status xxemul_set_guest_environment(xxemul *emulator, const char *name, const char *value);
/** Create a replacement emulator after a Linux memfd exec; caller owns both. */
XXEMUL_API xxemul *xxemul_create_exec_successor(xxemul *emulator, xxemul_status *status);
XXEMUL_API int xxemul_process_exit_code(const xxemul *emulator);
/** Post ordinary window input to a stopped Windows guest through its real
 * PostMessageA service. The window must belong to the current guest thread.
 * CPU state is preserved; queued message effects remain. No process runs on
 * the host. Calling during an emulator step or on another platform fails. */
XXEMUL_API xxemul_status xxemul_post_window_message(xxemul *emulator, uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam);
/** Optional process-backend diagnostic; NULL when none is available.
 * The returned string belongs to the emulator and may change on the next call. */
XXEMUL_API const char *xxemul_process_error(const xxemul *emulator);
XXEMUL_API void xxemul_destroy(xxemul *emulator);

/** Machine save-state: write the whole machine (CPU, x87, memory, video and
 * device state, and for MS-DOS the process session: drives, open files with
 * their positions, FCB files, directory searches, the EXEC parent stack) to a
 * versioned file, and restore it later.
 *
 * Load into an emulator created for the same kind of machine: architecture,
 * CPU model and memory region must match, else XXEMUL_STATUS_UNSUPPORTED_IMAGE.
 * A load is transactional: on any failure the live machine is unchanged.
 * Callbacks, hooks and other host-owned attachments of the live emulator are
 * kept. Host files are not part of a state: open files, disk images and
 * floppies are re-attached by path (XXEMUL_STATUS_IO_ERROR if one is gone), and
 * their content is whatever is on disk at load time.
 *
 * Supported for self-contained machines (MS-DOS, bare CPU images, and CP/M
 * through xxemul_cpm_save_state) and for a Linux/FreeBSD ELF process. Such a
 * process loads only into a machine started from the same ELF file; the content
 * of its open files is in the state (that file model keeps a file in memory
 * from open to close), and the successor of an execve cannot be saved. A machine
 * with another OS personality (Windows, Win16, OS/2, Darwin, AmigaOS) returns
 * XXEMUL_STATUS_UNSUPPORTED_IMAGE. Call between steps, never from a callback.
 * A state file belongs to the emulator build that wrote it. */
XXEMUL_API xxemul_status xxemul_save_state(xxemul *emulator, const char *path);
XXEMUL_API xxemul_status xxemul_load_state(xxemul *emulator, const char *path);
/** Called by xxemul_load_state_ex before anything changes, with the caller blob
 * stored by xxemul_save_state_ex (NULL and 0 when the file has none). Return
 * nonzero to accept it; zero refuses the whole load. The bytes are only valid
 * during the call. */
typedef int (*xxemul_state_extra_callback)(void *context, const void *extra, size_t extra_size);
/** As above, with an optional opaque caller blob stored beside the machine (a
 * frontend or wrapper keeps its own state there) and an optional diagnostic
 * written to error (error_size bytes, always terminated). */
XXEMUL_API xxemul_status xxemul_save_state_ex(xxemul *emulator, const char *path, const void *extra, size_t extra_size,
                                              char *error, size_t error_size);
XXEMUL_API xxemul_status xxemul_load_state_ex(xxemul *emulator, const char *path, xxemul_state_extra_callback accept_extra,
                                              void *extra_context, char *error, size_t error_size);

/** Real-mode segment:offset to 20-bit physical address. */
XXEMUL_API uint32_t xxemul_dos_linear(uint16_t segment, uint16_t offset);
XXEMUL_API xxemul_status xxemul_dos_get_exit_code(const xxemul *emulator, uint8_t *exit_code);
/** Enqueue an ASCII key for INT 16h; scan code is returned in AH. */
XXEMUL_API xxemul_status xxemul_dos_push_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code);
/* Like a key pressed on the keyboard: a program with its own INT 09h handler gets the scan codes
 * through IRQ1; otherwise the same as xxemul_dos_push_key. The key stays down until the next typed
 * key or xxemul_dos_release_typed_key, so that a program polling its own key state can see it. */
XXEMUL_API xxemul_status xxemul_dos_type_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code);
XXEMUL_API xxemul_status xxemul_dos_release_typed_key(xxemul *emulator);
/** Enqueue one byte for the OS/2 process console. */
XXEMUL_API xxemul_status xxemul_os2_push_key(xxemul *emulator, uint8_t ascii);
/** Enqueue an OS/2 console key, including its hardware scan code. */
XXEMUL_API xxemul_status xxemul_os2_push_key_event(xxemul *emulator, uint8_t ascii, uint8_t scan_code);
/** Mount a FAT12/16/32 disk image as drive `drive` (A..Z) with file-level
 * access for the OS/2 process. Call after the process has been started. */
XXEMUL_API xxemul_status xxemul_os2_mount_image(xxemul *emulator, char drive, const char *image_path, int writable);
/** Expose a host folder as drive `drive` (D..Z) of the OS/2 process. Call
 * after the process has been started. */
XXEMUL_API xxemul_status xxemul_os2_mount_drive(xxemul *emulator, char drive, const char *host_directory);
XXEMUL_API xxemul_status xxemul_dos_set_output_callback(xxemul *emulator, xxemul_dos_output_callback callback, void *context);
/** Configure a real-mode DOS guest after process initialization. A nonzero
 * value models an absent external 8087. WAIT completes immediately, and x87
 * ESC memory operands perform the CPU's word read without a coprocessor
 * result. Zero restores x87 emulation. */
XXEMUL_API xxemul_status xxemul_dos_set_no_8087(xxemul *emulator, int disabled);
/* By default HLT ends the run with XXEMUL_STATUS_HALTED. When waits is nonzero, HLT with interrupts
 * enabled idles until the next interrupt, as on a PC; each idle step advances the guest clock. */
XXEMUL_API xxemul_status xxemul_dos_set_hlt_waits(xxemul *emulator, int waits);
/* Set the DPMI heap size in MiB before a DOS guest enters DPMI. The default is 16 MiB. */
XXEMUL_API xxemul_status xxemul_dos_set_dpmi_memory(xxemul *emulator, uint32_t mib);
/** Render 0xAARRGGBB pixels into rows of stride_pixels uint32_t values. */
XXEMUL_API xxemul_status xxemul_display_render(xxemul *emulator, uint32_t *pixels, size_t stride_pixels);
/** Rasterize 80x25 interleaved character and VGA attribute bytes to 640x480 ARGB. */
XXEMUL_API xxemul_status xxemul_display_render_text(const uint8_t *cells, uint32_t *pixels, size_t stride_pixels);
XXEMUL_API uint8_t xxemul_display_get_mode(const xxemul *emulator);

XXEMUL_API xxemul_arch xxemul_get_arch(const xxemul *emulator);
/* Select only the requested Mach-O CPU. A zero request accepts any supported CPU. */
XXEMUL_API int xxemul_select_macho_slice_for(xxemul_image_format requested, const void *prefix, size_t prefix_size, uint64_t file_size,
                                  uint64_t *offset_out, uint64_t *length_out, uint32_t *cpu_out, uint32_t *subtype_out);
/* Inspect a universal Mach-O table, preferring enabled ARM64e, ARM64, x86-64,
 * ARM32, then i386. Return 32/64 on selection, 0 if unsupported, -1 if invalid.
 * Outputs are written only on success. Validate the thin header separately. */
XXEMUL_API int xxemul_select_macho_slice(const void *prefix, size_t prefix_size, uint64_t file_size,
                              uint64_t *offset_out, uint64_t *length_out, uint32_t *cpu_out, uint32_t *subtype_out);
/* Inspect a thin header and its load commands without mapping guest memory.
 * Checks the executable entry mapping, not instruction or import support. */
XXEMUL_API int xxemul_probe_macho_entry(const void *prefix, size_t prefix_size, uint64_t file_size);

/* Raw CPU subtype including capability bits from the loaded Mach-O slice.
 * Zero for other formats and CPU_SUBTYPE_ARM64_ALL. */
XXEMUL_API uint32_t xxemul_get_macho_cpu_subtype(const xxemul *emulator);
XXEMUL_API xxemul_mode xxemul_get_mode(const xxemul *emulator);
/** The mapped region base. DOS returns zero because the region contains
 * flat physical memory, rather than only the program/module bytes. */
XXEMUL_API uint64_t xxemul_get_region_address(const xxemul *emulator);
XXEMUL_API size_t xxemul_get_region_size(const xxemul *emulator);

XXEMUL_API xxemul_status xxemul_read_memory(xxemul *emulator, uint64_t address, void *buffer, size_t size);
XXEMUL_API xxemul_status xxemul_write_memory(xxemul *emulator, uint64_t address, const void *buffer, size_t size);

/** Read-only snapshot of the modeled x87 and XMM fields in FXSAVE layout. */
XXEMUL_API xxemul_status xxemul_get_x86_fxsave(const xxemul *emulator, uint8_t bytes[512]);
XXEMUL_API xxemul_status xxemul_get_x86_state(const xxemul *emulator, xxemul_x86_state *state);
XXEMUL_API xxemul_status xxemul_set_x86_state(xxemul *emulator, const xxemul_x86_state *state);
/** Controls decoding of undocumented x86 opcodes for formatting and execution.
 * Enabled by default when supported. Pass zero to disable or nonzero to enable.
 * Enabling returns XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION if the decoder lacks
 * this option. A NULL or non-x86 emulator returns XXEMUL_STATUS_INVALID_ARGUMENT. */
XXEMUL_API xxemul_status xxemul_set_x86_undocumented_opcodes(xxemul *emulator, int enabled);
XXEMUL_API xxemul_status xxemul_get_ppc_state(const xxemul *emulator, xxemul_ppc_state *state);
XXEMUL_API xxemul_status xxemul_set_ppc_state(xxemul *emulator, const xxemul_ppc_state *state);
XXEMUL_API xxemul_status xxemul_get_spu_state(const xxemul *emulator, xxemul_spu_state *state);
XXEMUL_API xxemul_status xxemul_set_spu_state(xxemul *emulator, const xxemul_spu_state *state);
XXEMUL_API xxemul_status xxemul_get_riscv_state(const xxemul *emulator, xxemul_riscv_state *state);
XXEMUL_API xxemul_status xxemul_set_riscv_state(xxemul *emulator, const xxemul_riscv_state *state);
XXEMUL_API xxemul_status xxemul_get_sparc_state(const xxemul *emulator, xxemul_sparc_state *state);
XXEMUL_API xxemul_status xxemul_set_sparc_state(xxemul *emulator, const xxemul_sparc_state *state);
XXEMUL_API xxemul_status xxemul_get_mos65xx_state(const xxemul *emulator, xxemul_mos65xx_state *state);
XXEMUL_API xxemul_status xxemul_set_mos65xx_state(xxemul *emulator, const xxemul_mos65xx_state *state);
XXEMUL_API xxemul_status xxemul_get_z80_state(const xxemul *emulator, xxemul_z80_state *state);
XXEMUL_API xxemul_status xxemul_set_z80_state(xxemul *emulator, const xxemul_z80_state *state);
XXEMUL_API xxemul_status xxemul_get_m680x_state(const xxemul *emulator, xxemul_m680x_state *state);
XXEMUL_API xxemul_status xxemul_set_m680x_state(xxemul *emulator, const xxemul_m680x_state *state);
XXEMUL_API xxemul_status xxemul_get_arm_state(const xxemul *emulator, xxemul_arm_state *state);
XXEMUL_API xxemul_status xxemul_set_arm_state(xxemul *emulator, const xxemul_arm_state *state);
XXEMUL_API xxemul_status xxemul_get_mips_state(const xxemul *emulator, xxemul_mips_state *state);
/* Changing PC cancels a pending delayed branch. Scalar register changes at
 * the same PC preserve it so a debugger can stop inside the delay slot. */
XXEMUL_API xxemul_status xxemul_set_mips_state(xxemul *emulator, const xxemul_mips_state *state);
XXEMUL_API xxemul_status xxemul_get_mips64_state(const xxemul *emulator, xxemul_mips64_state *state);
/* As for MIPS32, a PC change cancels a delayed branch, while scalar changes
 * at the same PC preserve it. Any state write invalidates LL/SC reservations. */
XXEMUL_API xxemul_status xxemul_set_mips64_state(xxemul *emulator, const xxemul_mips64_state *state);

XXEMUL_API xxemul_status xxemul_get_m68k_state(const xxemul *emulator, xxemul_m68k_state *state);
/* Rejects odd PC. A7 is authoritative for the bank selected by the supplied
 * SR.S; the other bank is copied unchanged. Clears the stopped/halted state.
 * Exceptions use the vector table at zero when mapped and nonzero; otherwise
 * illegal instructions return UNSUPPORTED_INSTRUCTION, address errors return
 * ADDRESS_FAULT, and other exceptions return HALTED. With debug traps enabled,
 * ILLEGAL returns BREAKPOINT with PC advanced by two bytes. */
XXEMUL_API xxemul_status xxemul_set_m68k_state(xxemul *emulator, const xxemul_m68k_state *state);

XXEMUL_API xxemul_status xxemul_step(xxemul *emulator, xxemul_step_info *info);
XXEMUL_API xxemul_status xxemul_run(xxemul *emulator, uint64_t instruction_limit, uint64_t *instructions_executed);

/** Returns the required character count, excluding the terminating NUL. */
XXEMUL_API size_t xxemul_format_current(xxemul *emulator, char *buffer, size_t buffer_size);
/** Decodes one instruction at a linear guest address with the CPU profile,
 * execution mode and decode options the emulator uses for its own
 * instructions (cdisasm), without executing it or changing guest state.
 * pc is the instruction address the decoder uses for relative targets: the
 * code-segment offset (IP) in x86 segmented modes, otherwise address.
 * Up to bytes_capacity encoded bytes are copied to bytes when it is non-NULL.
 * Returns the instruction length, or zero when the bytes cannot be read or
 * decoded (text then receives an empty string). Text uses the syntax of
 * xxemul_format_current. Supported: x86, ARM, MIPS, M68K, Z80 families. */
XXEMUL_API uint32_t xxemul_disassemble_at(xxemul *emulator, uint64_t address, uint64_t pc, uint8_t *bytes, size_t bytes_capacity, char *text,
                                          size_t text_size);

XXEMUL_API const char *xxemul_status_string(xxemul_status status);

/* ------------------------------------------------------------------------ */
/*  Debugger support                                                        */
/* ------------------------------------------------------------------------ */

/** Guest stdout/stderr bytes from any platform layer (DOS, Windows, Linux).
 * stream is 1 for stdout and 2 for stderr. When set, it takes precedence over
 * the per-byte DOS output callback and over writing to the host streams. */
typedef void (*xxemul_output_callback)(void *context, int stream, const void *bytes, size_t size);

/** Observes guest data accesses made by xxemul_step (instruction fetches
 * and debugger-originated xxemul_read_memory/xxemul_write_memory calls are
 * not reported). is_write is nonzero for stores. */
typedef void (*xxemul_memory_hook)(void *context, uint64_t address, size_t size, int is_write);

/** Writes the output that the C runtime of a running guest still holds in its
 * buffers. Call it when the run stops before the guest has ended. */
XXEMUL_API xxemul_status xxemul_flush_output(xxemul *emulator);
XXEMUL_API xxemul_status xxemul_set_output_callback(xxemul *emulator, xxemul_output_callback callback, void *context);
XXEMUL_API xxemul_status xxemul_set_memory_hook(xxemul *emulator, xxemul_memory_hook hook, void *context);

/** Optional counters for nonempty xxemul_read_memory and xxemul_write_memory
 * attempts during interpreter steps, including faults. Excludes x86 fetches
 * and calls outside a step. Direct memory paths such as xxemul_run batches
 * bypass these counters. Counts are per call, independent of byte length.
 * Nanoseconds use the host monotonic clock (zero when unavailable). Read
 * and write times include validation. Validation measures the Windows data
 * permission check, or the flat region bounds check on other platforms. */
typedef struct xxemul_memory_metrics {
    uint64_t read_count, read_ns;
    uint64_t write_count, write_ns;
    uint64_t validation_count, validation_ns;
} xxemul_memory_metrics;

/** Attach between steps. The caller initializes the counters and keeps them
 * alive until detaching with NULL or destroying this emulator. */
XXEMUL_API xxemul_status xxemul_set_memory_metrics(xxemul *emulator, xxemul_memory_metrics *metrics);

/** When enabled, a guest INT3 or INT 3 outside DOS returns
 * XXEMUL_STATUS_BREAKPOINT instead of halting the emulator; in DOS an installed vector 3 handler takes precedence. On M68K this
 * intercepts ILLEGAL (0x4AFC), advances PC by two, and leaves TRAP #15 alone. */
XXEMUL_API xxemul_status xxemul_set_debug_traps(xxemul *emulator, int enabled);
/** Automatic Windows native-fault dispatch is enabled by default. Disabling it
 * exposes raw fault statuses at the native step boundary for host-side API
 * probes/debugging. Explicit software exception APIs and existing active handlers still run normally.
 * This does not turn an unhandled exception into successful execution. */
XXEMUL_API xxemul_status xxemul_set_windows_fault_dispatch(xxemul *emulator, int enabled);
XXEMUL_API void xxemul_windows_trace_record(xxemul *emulator);
XXEMUL_API int xxemul_windows_trace_active(void);
XXEMUL_API void xxemul_windows_trace_dump(void);
/** Enumerate the PE guest executable and live file-backed libraries.
 * Synthetic API modules are excluded. Paths are borrowed, end is exclusive,
 * and code is zero for a data-only mapping. */
typedef void (*xxemul_windows_image_fn)(void *user, const char *path, uint64_t base, uint64_t end, uint64_t code);
XXEMUL_API int xxemul_windows_visit_images(const xxemul *emulator, xxemul_windows_image_fn visit, void *user);
/* The load identifier is zero for the primary image and stable for the
 * lifetime of each DLL mapping, including repeated LoadLibrary references. */
typedef void (*xxemul_windows_image_ex_fn)(void *user, const char *path, uint64_t base, uint64_t end, uint64_t code, uint32_t load_id);
XXEMUL_API int xxemul_windows_visit_images_ex(const xxemul *emulator, xxemul_windows_image_ex_fn visit, void *user);
/* Pseudo-operation at a Windows loader dispatch address, or NULL for guest code. */
XXEMUL_API const char *xxemul_windows_loader_operation(const xxemul *emulator, uint64_t address);

/* Verified return PC and minimum post-return SP for the active TLS
 * callback or DllMain. Returns zero outside a loader callback. */
XXEMUL_API int xxemul_windows_callback_return(const xxemul *emulator, uint64_t *pc, uint64_t *sp);

/** Opt-in native-required DLL names. Empty selection preserves the modeled
 * policy. Names are copied before process start; missing selected files never
 * fall back to synthetic modules. PE32/PE64 x86 only; no live policy changes. */
#define XXEMUL_WINDOWS_NATIVE_DLL_MAX_NAMES 16u
#define XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY 48u
XXEMUL_API xxemul_status xxemul_validate_windows_native_dlls(const char *const *names, size_t count);
XXEMUL_API xxemul_status xxemul_set_windows_native_dlls(xxemul *emulator, const char *const *names, size_t count);
/** Opt-in default EXE activation context. Disabled by default; disabled mode
 * does not probe manifests or an assembly store. Enable/unset before process
 * start only. PE32/PE64 x86 EXEs; DLL-as-main and other architectures unsupported. */
XXEMUL_API xxemul_status xxemul_set_windows_activation_context(xxemul *emulator, int enabled);
/** Opt in to legacy prefix-based API-set resolution. The default profile accepts
 * only exact versioned contract/export mappings. Compatibility mode also emits
 * a diagnostic for every fallback. Enable before xxemul_start_process(). */
XXEMUL_API xxemul_status xxemul_set_windows_api_set_compatibility(xxemul *emulator, int enabled);

/** Guest-observable analysis values. The default profile is non-deterministic:
 * wall-clock/calendar calls and UUID generation use the host. Deterministic
 * mode derives FILETIME/SYSTEMTIME from epoch_unix plus the instruction clock,
 * applies a fixed timezone bias to local time, and generates UUIDs from
 * uuid_seed. Account names remain modeled values in both profiles. */
typedef struct xxemul_windows_analysis_profile {
    int deterministic;
    int64_t epoch_unix;             /* Seconds since 1970-01-01 UTC. */
    int32_t timezone_bias_minutes;  /* UTC = local + bias; zero selects UTC. */
    uint64_t uuid_seed;
} xxemul_windows_analysis_profile;
XXEMUL_API void xxemul_windows_analysis_profile_default(xxemul_windows_analysis_profile *profile);
/** Select before xxemul_start_process(). Child processes inherit the profile;
 * each process has its own generator cursor. */
XXEMUL_API xxemul_status xxemul_set_windows_analysis_profile(xxemul *emulator, const xxemul_windows_analysis_profile *profile);
XXEMUL_API xxemul_status xxemul_get_windows_analysis_profile(const xxemul *emulator, xxemul_windows_analysis_profile *profile);

/** Opt-in copy-on-write storage for a Windows process tree. The initial
 * snapshot and every guest mutation are confined to a private temporary
 * directory. Budgets include the initial files and bytes; zero selects the
 * defaults (256 MiB, 16384 files and 65536 operations). parent_directory is
 * an optional existing host directory outside every mounted guest root.
 * Paths passed to or reported by the scratch API are UTF-8 on Windows
 * hosts and native byte paths on other hosts. On Windows, enable returns
 * XXEMUL_STATUS_INVALID_PATH_ENCODING if a source name has invalid UTF-16.
 * Call xxemul_destroy or xxemul_windows_scratch_discard to remove the private
 * directory if it was not committed. On Windows, enabling with the same
 * parent also reclaims marked scratch directories of dead host processes.
 * A registry file attached before this call moves into the snapshot when it is
 * inside a mounted guest root: later changes go to the snapshot's copy. With a
 * registry file elsewhere the call returns XXEMUL_STATUS_INVALID_ARGUMENT. */
typedef struct xxemul_windows_scratch_config {
    const char *parent_directory;
    uint64_t max_bytes;
    uint64_t max_files;
    uint64_t max_operations;
} xxemul_windows_scratch_config;

typedef enum xxemul_windows_scratch_operation {
    XXEMUL_WINDOWS_SCRATCH_CREATE = 1,
    XXEMUL_WINDOWS_SCRATCH_WRITE = 2,
    XXEMUL_WINDOWS_SCRATCH_DELETE = 3,
    XXEMUL_WINDOWS_SCRATCH_RENAME = 4,
    XXEMUL_WINDOWS_SCRATCH_METADATA = 5,
    XXEMUL_WINDOWS_SCRATCH_MKDIR = 6,
    XXEMUL_WINDOWS_SCRATCH_RMDIR = 7
} xxemul_windows_scratch_operation;

/* Paths and operation names are borrowed for the duration of the callback.
 * A missing original/new file has exists=0 and an all-zero digest. metadata
 * contains the portable host mode bits or Windows file attributes. Digests
 * are computed on demand. A new digest is available for the latest entry
 * at a path when its file can still be read from the snapshot.
 * It is the digest of the entry's own file, also after a directory above
 * it was renamed; it stays zero when another file took the entry's path and
 * the entry's file cannot be followed.
 * Earlier versions retain their sizes and metadata. */
typedef struct xxemul_windows_scratch_entry {
    const char *path;          /* Drive-qualified, for example C:/payload.bin. */
    const char *related_path;  /* Rename destination/source when applicable. */
    xxemul_windows_scratch_operation operation;
    uint8_t original_sha256[32], new_sha256[32];
    uint64_t original_size, new_size;
    uint32_t original_metadata, new_metadata;
    uint8_t original_exists, new_exists;
} xxemul_windows_scratch_entry;
typedef int (*xxemul_windows_scratch_visitor)(void *user, const xxemul_windows_scratch_entry *entry);

/* A regular file as it is in the snapshot now, however it got there. */
typedef struct xxemul_windows_scratch_file {
    const char *path; /* Drive-qualified, borrowed for the callback. */
    uint64_t size;
    uint32_t metadata;
    uint8_t sha256[32];
} xxemul_windows_scratch_file;
typedef int (*xxemul_windows_scratch_file_visitor)(void *user, const xxemul_windows_scratch_file *file);

/* A key (name is NULL) or one of its values (an empty name is the default
 * value). key and name are UTF-16 with a final zero, as the guest wrote
 * them; the key path starts with a root such as HKEY_CURRENT_USER. Roots
 * themselves are not visited. All pointers are borrowed for the callback. */
typedef struct xxemul_windows_registry_entry {
    const uint16_t *key, *name;
    uint32_t type;
    const uint8_t *data;
    size_t size;
} xxemul_windows_registry_entry;
typedef int (*xxemul_windows_registry_visitor)(void *user, const xxemul_windows_registry_entry *entry);

XXEMUL_API xxemul_status xxemul_windows_scratch_enable(xxemul *emulator, const xxemul_windows_scratch_config *config);
XXEMUL_API xxemul_status xxemul_windows_scratch_visit(xxemul *emulator, xxemul_windows_scratch_visitor visitor, void *user);
/* Visit every file now under an absolute guest directory, in no particular
 * order. A directory that does not exist has no files. */
XXEMUL_API xxemul_status xxemul_windows_scratch_list(xxemul *emulator, const char *guest_directory,
                                                     xxemul_windows_scratch_file_visitor visitor, void *user);
/* Visit the keys and values of the session's registry, in no particular order. */
XXEMUL_API xxemul_status xxemul_windows_registry_visit(xxemul *emulator, xxemul_windows_registry_visitor visitor, void *user);
/* Extraction reporting validates that a host report/output path is fresh and
 * outside every mounted input root, and that a guest destination is absent. */
XXEMUL_API xxemul_status xxemul_windows_scratch_validate_host_path(xxemul *emulator, const char *path);
XXEMUL_API xxemul_status xxemul_windows_scratch_require_fresh(xxemul *emulator, const char *guest_directory);
/* Commit publishes a complete drive-directory snapshot (C/, D/, ...) beneath
 * a fresh destination outside the mounted roots. If the destination already
 * exists, commit returns XXEMUL_STATUS_ALREADY_EXISTS. */
XXEMUL_API xxemul_status xxemul_windows_scratch_commit(xxemul *emulator, const char *destination);
XXEMUL_API xxemul_status xxemul_windows_scratch_discard(xxemul *emulator);

/** Attach an opt-in Windows guest registry INI. Call after xxemul_start_process
 * and before running the guest. The UTF-8 path is resolved from the host working
 * directory and copied. An existing snapshot is loaded. A missing file starts
 * empty and is created on the first persistent registry change. Guest processes
 * in this session share the registry. Only one session may write the same file
 * at a time. Pass NULL to share an in-memory registry without opening a file. */
XXEMUL_API xxemul_status xxemul_windows_push_console_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code);

/** Keyboard of a guest that reads its standard input as a terminal: Windows
 * console, OS/2, Linux, FreeBSD, Darwin and AmigaDOS programs. All of them share
 * one line editor (Enter, Backspace, Ctrl+D). Without a mode, Unix and AmigaDOS
 * guests read end of file at once, the others wait. In the live modes a read
 * without a complete line stops the run with XXEMUL_STATUS_INPUT_REQUIRED and
 * is repeated by the next run. */
typedef enum xxemul_console_mode {
    XXEMUL_CONSOLE_DEFAULT = 0,
    XXEMUL_CONSOLE_LIVE = 1,        /* keys arrive through xxemul_console_push_key */
    XXEMUL_CONSOLE_INTERACTIVE = 2, /* the same, typed by a person: echo the keys, report a terminal */
    XXEMUL_CONSOLE_ENDED = 3,       /* no more keys: queued text, then end of file */
    XXEMUL_CONSOLE_FILE = 4,        /* live bytes from a redirected file */
    XXEMUL_CONSOLE_DEVICE = 5       /* live bytes from a character device such as NUL */
} xxemul_console_mode;
XXEMUL_API xxemul_status xxemul_console_set_mode(xxemul *emulator, xxemul_console_mode mode);
/** Size of the file behind XXEMUL_CONSOLE_FILE and the offset of its first
 * pushed byte. With it a Windows guest can ask for the size of its standard
 * input and gets complete reads. Call after xxemul_console_set_mode. */
XXEMUL_API xxemul_status xxemul_console_set_input_size(xxemul *emulator, uint64_t size, uint64_t position);
/** Report stdout and stderr independently of keyboard input. Zero keeps a
 * console. A character device such as NUL has no console screen. */
enum { XXEMUL_OUTPUT_CONSOLE = 0, XXEMUL_OUTPUT_FILE = 1, XXEMUL_OUTPUT_PIPE = 2, XXEMUL_OUTPUT_DEVICE = 3 };
XXEMUL_API xxemul_status xxemul_console_set_output_redirected(xxemul *emulator, int out_redirected, int err_redirected);
/** Position and size of the files behind redirected standard streams. Channel 0
 * is the input, 1 stdout, 2 stderr. The callback returns the position or the
 * size, or -1 when the stream has none. After a SEEK of channel 0 the next
 * pushed byte must come from the new position. It may run inside a step. */
typedef enum xxemul_console_file_op {
    XXEMUL_CONSOLE_FILE_TELL = 0,
    XXEMUL_CONSOLE_FILE_SIZE = 1,
    XXEMUL_CONSOLE_FILE_SEEK = 2,  /* to an absolute offset */
    XXEMUL_CONSOLE_FILE_RESIZE = 3, /* the position does not change */
    /* Times in units of 100 ns since 1601, and a number that tells files apart. */
    XXEMUL_CONSOLE_FILE_CREATED = 4,
    XXEMUL_CONSOLE_FILE_ACCESSED = 5,
    XXEMUL_CONSOLE_FILE_MODIFIED = 6,
    XXEMUL_CONSOLE_FILE_INDEX = 7
} xxemul_console_file_op;
typedef int64_t (*xxemul_console_file_callback)(void *context, int channel, xxemul_console_file_op op, int64_t offset);
XXEMUL_API xxemul_status xxemul_console_set_file_callback(xxemul *emulator, xxemul_console_file_callback callback, void *context);
/** LIMIT_REACHED when the queue is full: offer the key again after a run. */
XXEMUL_API xxemul_status xxemul_console_push_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code);
/** 0: takes no console keys, 1: takes nothing else, 2: may also open windows. */
XXEMUL_API int xxemul_console_program(const xxemul *emulator);
/** Whether the terminal of the guest itself makes signals of Ctrl+C and Ctrl+Z (Linux and BSD programs). */
XXEMUL_API int xxemul_console_signals(const xxemul *emulator);
XXEMUL_API xxemul_status xxemul_windows_set_registry_file(xxemul *emulator, const char *path);
/* Mount a FAT12/16/32 disk image as drive `drive` (A..Z) with file-level access. */
XXEMUL_API xxemul_status xxemul_windows_mount_image(xxemul *emulator, char drive, const char *image_path, int writable);
/* Expose a host folder as drive `drive` (D..Z). Drive C: is the working
 * directory. Works before and after the process starts; guest child processes
 * inherit the folder drives. */
XXEMUL_API xxemul_status xxemul_windows_mount_drive(xxemul *emulator, char drive, const char *host_directory);
/* Mount a FAT12/16/32 disk image at a guest path prefix (for Unix guests, which
 * have no drive letters). Files under `prefix` are served from the image. Call
 * after the process has been started. */
XXEMUL_API xxemul_status xxemul_linux_mount_image(xxemul *emulator, const char *prefix, const char *image_path, int writable);
/* Expose a host folder at a guest path prefix such as "/mnt/d" (Linux and
 * FreeBSD guests). Call after the process has been started. */
XXEMUL_API xxemul_status xxemul_linux_mount_directory(xxemul *emulator, const char *prefix, const char *host_directory);
/* The host folder with the system files of a dynamically linked Linux, FreeBSD,
 * NetBSD or OpenBSD program, laid out as on the system: libexec/ld-elf.so.1, lib/libc.so.7, ... The guest
 * sees it as "/". Call before the process is started. */
XXEMUL_API xxemul_status xxemul_linux_set_root(xxemul *emulator, const char *host_directory);
/* As above, for the Darwin/macOS (Mach-O) guest. Call after the process starts. */
XXEMUL_API xxemul_status xxemul_darwin_mount_image(xxemul *emulator, const char *prefix, const char *image_path, int writable);
XXEMUL_API xxemul_status xxemul_darwin_mount_directory(xxemul *emulator, const char *prefix, const char *host_directory);
/* Expose a host folder as an AmigaDOS volume; `volume` has no colon ("DH1").
 * Call after the process has been started. */
XXEMUL_API xxemul_status xxemul_amigaos_mount_volume(xxemul *emulator, const char *volume, const char *host_directory);
/** Select the modeled Windows guest administrator account profile before
 * executing the guest. The standard profile is the default. Windows child
 * processes inherit the profile. Host privileges are unaffected. */
/* The Windows version a PE guest runs under. DEFAULT is Windows 10 with every
 * function the emulator has; the others also hide the system DLLs and functions
 * that version does not have yet, so a program that needs a newer Windows fails
 * as it does there, and xxemul_process_error() names what is missing.
 * Windows 95 and 98 run 32-bit x86 programs only, XP and 7 no ARM programs.
 * XP is version 5.1 SP3 for 32-bit programs and 5.2 SP2 for 64-bit ones.
 * Call before xxemul_start_process(). Child processes inherit it. */
typedef enum xxemul_windows_version {
    XXEMUL_WINDOWS_VERSION_DEFAULT = 0,
    XXEMUL_WINDOWS_VERSION_95 = 1,
    XXEMUL_WINDOWS_VERSION_98 = 2,
    XXEMUL_WINDOWS_VERSION_XP = 3,
    XXEMUL_WINDOWS_VERSION_7 = 4,
    XXEMUL_WINDOWS_VERSION_10 = 5,
    XXEMUL_WINDOWS_VERSION_11 = 6
} xxemul_windows_version;
XXEMUL_API xxemul_status xxemul_windows_set_version(xxemul *emulator, xxemul_windows_version version);

/* Data Execution Prevention: whether a PE guest can run code from data pages.
 * AUTO does what Windows does: always on for 64-bit programs, for 32-bit ones
 * on when the header has NX_COMPAT, and off on Windows 95 and 98. OFF lets
 * packers run that need it although their header says otherwise, such as FSG
 * 1.33; ON also protects old programs. Call before the first step, before or
 * after xxemul_start_process(). Child processes inherit it. */
typedef enum xxemul_windows_dep {
    XXEMUL_WINDOWS_DEP_AUTO = 0,
    XXEMUL_WINDOWS_DEP_OFF = 1,
    XXEMUL_WINDOWS_DEP_ON = 2
} xxemul_windows_dep;
XXEMUL_API xxemul_status xxemul_windows_set_dep(xxemul *emulator, xxemul_windows_dep dep);

/* The exact text after the program name on the command line of a Windows
 * guest (UTF-8). xxemul_start_process() quotes its arguments; programs such as
 * find.exe read the quotes themselves. The text is also split into argv. Call
 * it after xxemul_start_process() and before the first step. */
XXEMUL_API xxemul_status xxemul_windows_set_command_line(xxemul *emulator, const char *arguments);

XXEMUL_API xxemul_status xxemul_windows_set_guest_administrator(xxemul *emulator, int enabled);
/** Model an AMD64 system for Windows guest architecture queries. A 32-bit
 * x86 process still executes x86 code. Windows child processes inherit the
 * setting. Call after xxemul_start_process and before executing the guest. */
XXEMUL_API xxemul_status xxemul_windows_set_native_amd64(xxemul *emulator, int enabled);
/** Limit the CIL instructions of a managed (.NET) Windows program. The whole
 * program runs within one xxemul_step(), so the limit of xxemul_run() does not
 * stop it. The default is 1048576; UINT64_MAX removes the limit, and a program
 * that never ends then never returns. Zero is rejected. Windows child
 * processes inherit the setting. */
XXEMUL_API xxemul_status xxemul_windows_set_managed_limit(xxemul *emulator, uint64_t instructions);
/** Save the shared Windows session registry as Registry.ini in an existing
 * guest C: directory. The UTF-8 destination must stay inside the guest working
 * directory. This also exports an empty registry and preserves an existing
 * destination, except when it is this session's attached registry file. */
XXEMUL_API xxemul_status xxemul_windows_export_registry(xxemul *emulator, const char *guest_directory);
/** Linear address of the next instruction (CS base applied in DOS modes). */
XXEMUL_API xxemul_status xxemul_get_current_address(const xxemul *emulator, uint64_t *address);
/** Address of the current stack pointer, without reading guest memory.
 * Uses the DOS SS descriptor's stack width when present, independently of
 * the code mode, and wraps DOS segment-base plus offset to 32 bits. With DOS
 * paging disabled the A20 gate is applied; with paging enabled the address
 * is linear, without page-table translation. No segment access/limit check
 * is performed. ARM A32/T32 uses the low 32 bits of SP. M68K returns A7,
 * the active USP or SSP selected by SR.S. */
XXEMUL_API xxemul_status xxemul_get_stack_address(const xxemul *emulator, uint64_t *address);
/** Current effective x86 segment base, without reading guest memory.
 * Includes DOS descriptor/real-mode bases and Windows/Linux FS/GS TLS bases.
 * segment_index uses XXEMUL_X86_ES through XXEMUL_X86_GS. */
XXEMUL_API xxemul_status xxemul_x86_get_segment_base(const xxemul *emulator, unsigned segment_index, uint64_t *base);
/** Current Windows thread environment block on x86, ARM32 and AArch64.
 * Returns UNSUPPORTED_IMAGE when no Windows process is active. */
XXEMUL_API xxemul_status xxemul_get_windows_teb(const xxemul *emulator, uint64_t *address);
/** Linear address of segment:offset using the current segment state. */
XXEMUL_API xxemul_status xxemul_x86_linear_address(const xxemul *emulator, unsigned segment_index, uint64_t offset, uint64_t *address);
XXEMUL_API int xxemul_is_halted(const xxemul *emulator);
/** Exact modeled OS, mapped native Windows export or loaded ELF symbol
 * name, or NULL. ELF lookups accept the aligned PC of a Thumb function.
 * Native names include data exports and actual EAT ordinals when no safe name
 * is representable. No DLL is loaded by this query. The borrowed string must
 * be copied before another symbol operation, guest/memory mutation, module
 * lifetime change, or emulator destruction. No address-result cache is used. */
XXEMUL_API const char *xxemul_symbol_name(const xxemul *emulator, uint64_t address);
/** Exact Windows export name retaining module!selector qualification; the
 * same borrowed lifetime and read-only rules as xxemul_symbol_name apply. */
XXEMUL_API const char *xxemul_symbol_qualified_name(const xxemul *emulator, uint64_t address);

#ifdef __cplusplus
}
#endif

#endif
