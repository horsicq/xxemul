/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <xxemul/xxemul_legacy.h>
#include "xxemul_internal.h"
#include "xxemul_dos_bios_status.h"
#include "xxemul_dos_files.h"

#include <string.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>

#define XXEMUL_BCD(n) ((uint8_t)((((n) / 10) << 4) | ((n) % 10)))
#define XXEMUL_BIOS_RESET_STUB_OFFSET 0x0150u
#define XXEMUL_BIOS_RESET_VECTOR_ADDRESS 0xffff0u

/* The BIOS PIT divisor gives one period per 4096 completed guest instructions
 * at the default clock quantum.
 * Hardware requests are distinct from the BDA counter maintained by BIOS INT8.
 * Reserved F000:0A00/0A80 do not overlap the DOS/DPMI host/callback thunks. */
#define XXEMUL_BIOS_TIMER_PHYSICAL 0xf0a00u
#define XXEMUL_BIOS_USER_TIMER_PHYSICAL 0xf0a80u
#define XXEMUL_BIOS_PIT_RELOAD 65536u
static const uint8_t bios_timer_code[] = {
    /* STI; save AX/DS; DS=40h; increment 32-bit BDA tick; midnight latch;
     * INT1C; PIC EOI; restore DS/AX; IRET. All real-mode execution is guest
     * code, including a handler's saved-vector far-JMP or PUSHF/CALL FAR. */
    0xfbu, 0x50u, 0x1eu, 0xb8u, 0x40u, 0x00u, 0x8eu, 0xd8u, 0x83u, 0x06u, 0x6cu, 0x00u, 0x01u, 0x83u, 0x16u, 0x6eu, 0x00u, 0x00u, 0x83u, 0x3eu, 0x6eu,
    0x00u, 0x18u, 0x72u, 0x1bu, 0x77u, 0x08u, 0x81u, 0x3eu, 0x6cu, 0x00u, 0xb0u, 0x00u, 0x72u, 0x11u, 0xc7u, 0x06u, 0x6cu, 0x00u, 0x00u, 0x00u, 0xc7u,
    0x06u, 0x6eu, 0x00u, 0x00u, 0x00u, 0xc6u, 0x06u, 0x70u, 0x00u, 0x01u, 0xcdu, 0x1cu, 0xb0u, 0x20u, 0xe6u, 0x20u, 0x1fu, 0x58u, 0xcfu};

static void bios_iret_vector(uint8_t *memory, unsigned vector, uint16_t offset)
{
    uint8_t *entry = memory + vector * 4u;
    entry[0] = (uint8_t)offset;
    entry[1] = (uint8_t)(offset >> 8u);
    entry[2] = (uint8_t)(XXEMUL_DOS_ROM_SEGMENT & 0xffu);
    entry[3] = (uint8_t)(XXEMUL_DOS_ROM_SEGMENT >> 8u);
    memory[(XXEMUL_DOS_ROM_SEGMENT << 4u) + offset] = 0xcfu;
}

static void bios_store_word(uint8_t *at, uint16_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8u);
}

static void bios_font_vector(uint8_t *memory, unsigned vector, uint16_t offset)
{
    bios_store_word(memory + vector * 4u, offset);
    bios_store_word(memory + vector * 4u + 2u, XXEMUL_DOS_ROM_SEGMENT);
}

/* INT 43h points to the font of the current graphics mode, INT 1Fh to the upper 128 8x8 glyphs. */
static uint8_t bios_select_font(xxemul *emulator, unsigned height)
{
    bios_font_vector(emulator->region_data, 0x43u, height == 8u    ? XXEMUL_DOS_FONT_8X8_OFFSET
                                                   : height == 14u ? XXEMUL_DOS_FONT_8X14_OFFSET
                                                                   : XXEMUL_DOS_FONT_8X16_OFFSET);
    return (uint8_t)height;
}

static void bios_initialize_fonts(xxemul *emulator)
{
    uint8_t *rom = emulator->region_data + (XXEMUL_DOS_ROM_SEGMENT << 4u);
    for (unsigned c = 0u; c < 256u; ++c) {
        uint8_t *small = rom + (c < 128u ? XXEMUL_DOS_FONT_8X8_OFFSET + c * 8u : XXEMUL_DOS_FONT_8X8_HIGH_OFFSET + (c - 128u) * 8u);
        for (unsigned y = 0u; y < 16u; ++y) {
            rom[XXEMUL_DOS_FONT_8X16_OFFSET + c * 16u + y] = xxemul_display_font_row((uint8_t)c, 16u, y);
            if (y < 14u) rom[XXEMUL_DOS_FONT_8X14_OFFSET + c * 14u + y] = xxemul_display_font_row((uint8_t)c, 14u, y);
            if (y < 8u) small[y] = xxemul_display_font_row((uint8_t)c, 8u, y);
        }
    }
    bios_font_vector(emulator->region_data, 0x1fu, XXEMUL_DOS_FONT_8X8_HIGH_OFFSET);
    (void)bios_select_font(emulator, 16u);
}

void xxemul_bios_initialize_vectors(xxemul *emulator)
{
    /* DOS extenders read the model byte to choose an A20 control method.
     * Identify the emulated 8042 and cascaded PICs as PC/AT compatible.
     * The synthetic ROM has no boot code, so its reset entry halts. */
    static const uint8_t reset_vector[] = {
        0xeau, (uint8_t)(XXEMUL_BIOS_RESET_STUB_OFFSET & 0xffu), (uint8_t)(XXEMUL_BIOS_RESET_STUB_OFFSET >> 8u),
        (uint8_t)(XXEMUL_DOS_ROM_SEGMENT & 0xffu), (uint8_t)(XXEMUL_DOS_ROM_SEGMENT >> 8u), '1', '1', '/', '1', '5', '/', '8', '5', 0x00u, 0xfcu, 0x55u};
    uint8_t *memory = emulator->region_data;
    bios_initialize_fonts(emulator);
    /* A guest can save these entries through the IVT and chain to them. */
    bios_iret_vector(memory, 0x21u, XXEMUL_DOS_INT21_THUNK_OFFSET);
    bios_iret_vector(memory, 0x10u, XXEMUL_DOS_INT10_THUNK_OFFSET);
    bios_iret_vector(memory, 0x11u, XXEMUL_DOS_INT11_THUNK_OFFSET);
    bios_iret_vector(memory, 0x15u, XXEMUL_DOS_INT15_THUNK_OFFSET);
    bios_iret_vector(memory, 0x16u, XXEMUL_DOS_INT16_THUNK_OFFSET);
    bios_iret_vector(memory, 0x2fu, XXEMUL_DOS_INT2F_THUNK_OFFSET);
    /* A guest hardware hook can chain to the saved BIOS keyboard entry. */
    bios_iret_vector(memory, 0x09u, XXEMUL_DOS_INT09_THUNK_OFFSET);
    bios_iret_vector(memory, 0x1bu, 0x0180u);
    /* Serviced BIOS interrupts programs also invoke through the IVT (int86 /
     * geninterrupt), e.g. INT 12h memory size. Without an installed vector the
     * C-library far-call reads 0000:0000 and jumps there. */
    bios_iret_vector(memory, 0x12u, XXEMUL_DOS_INT12_THUNK_OFFSET);
    bios_iret_vector(memory, 0x13u, XXEMUL_DOS_INT13_THUNK_OFFSET);
    bios_iret_vector(memory, 0x14u, XXEMUL_DOS_INT14_THUNK_OFFSET);
    bios_iret_vector(memory, 0x17u, XXEMUL_DOS_INT17_THUNK_OFFSET);
    bios_iret_vector(memory, 0x1au, XXEMUL_DOS_INT1A_THUNK_OFFSET);
    /* LIM EMS: install the INT 67h handler and the "EMMXXXX0" driver-name
     * signature at the handler segment's offset 0Ah, which programs read to
     * confirm an Expanded Memory Manager is present. */
    bios_iret_vector(memory, 0x67u, XXEMUL_DOS_INT67_THUNK_OFFSET);
    memcpy(memory + (XXEMUL_DOS_ROM_SEGMENT << 4u) + 0x0au, "EMMXXXX0", 8u);
    /* XMS/HIMEM: a far-callable driver entry (INT 6Bh; RETF) plus the IRET stub
     * that routes INT 6Bh into the XMS handler. INT 2Fh AX=4310h hands the guest
     * a far pointer to the entry. */
    bios_iret_vector(memory, XXEMUL_DOS_XMS_VECTOR, XXEMUL_DOS_XMS_INT_THUNK_OFFSET);
    {
        uint8_t *rom = memory + (XXEMUL_DOS_ROM_SEGMENT << 4u);
        rom[XXEMUL_DOS_XMS_ENTRY_OFFSET + 0u] = 0xcdu; /* int */
        rom[XXEMUL_DOS_XMS_ENTRY_OFFSET + 1u] = XXEMUL_DOS_XMS_VECTOR;
        rom[XXEMUL_DOS_XMS_ENTRY_OFFSET + 2u] = 0xcbu; /* retf */
    }
    /* VGA static functionality table (INT 10h AH=1Bh offset 00h points here):
     * mode-support bitmaps, scan lines (200/350/400), char blocks and capability
     * flags a real VGA BIOS reports, so a guest's VGA path reads valid data. */
    {
        static const uint8_t vga_func_table[16] = {
            0xffu, 0xe0u, 0x0fu, 0x00u, 0x00u, 0x00u, 0x00u, 0x07u,
            0x02u, 0x08u, 0xffu, 0xffu, 0x00u, 0x00u, 0x00u, 0x00u};
        memcpy(memory + (XXEMUL_DOS_ROM_SEGMENT << 4u) + XXEMUL_DOS_VGA_FUNC_TABLE_OFFSET,
               vga_func_table, sizeof(vga_func_table));
    }
    /* Match the ROM default for the unused software vectors above EMS, but keep
     * the XMS dispatch vector (6Bh) installed above. */
    for (unsigned vector = 0x68u; vector <= 0x6fu; ++vector) {
        if (vector == XXEMUL_DOS_XMS_VECTOR) continue;
        bios_iret_vector(memory, vector, XXEMUL_DOS_IRET_STUB_OFFSET);
    }
    /* DOS 3.0 and later leave INT 33h at an IRET until a mouse driver loads
     * (only DOS 2 left 0000:0000). Programs call the vector to look for a
     * mouse and read AX = 0 as "no driver". */
    if (!emulator->dos_mouse.enabled) {
        /* The IRET of the INT 33h thunk: the native service still answers "no
         * mouse" there, and a program that reads the code sees a lone IRET. */
        uint8_t *thunk = memory + (XXEMUL_DOS_ROM_SEGMENT << 4u) + XXEMUL_DOS_INT33_THUNK_OFFSET;
        thunk[0] = 0x90u;
        bios_iret_vector(memory, 0x33u, XXEMUL_DOS_INT33_THUNK_OFFSET + 1u);
    }
    memory[(XXEMUL_DOS_ROM_SEGMENT << 4u) + XXEMUL_DOS_RETF_STUB_OFFSET] = 0xcbu;
    memory[(XXEMUL_DOS_ROM_SEGMENT << 4u) + XXEMUL_BIOS_RESET_STUB_OFFSET] = 0xf4u;
    memcpy(memory + XXEMUL_BIOS_RESET_VECTOR_ADDRESS, reset_vector, sizeof(reset_vector));
}

/* BDA 40:87h-8Ah: what an EGA/VGA BIOS leaves there. The Microsoft graphics
 * library checks them after INT 10h/1Bh and falls back to CGA when they are 0. */
void xxemul_dos_store_video_switches(xxemul *emulator)
{
    const unsigned adapter = emulator->machine_profile.video_adapter;
    uint8_t *bda = emulator->region_data + 0x487u;
    bda[0] = adapter >= XXEMUL_VIDEO_ADAPTER_EGA ? 0x60u : 0u; /* 256 KiB, color, active */
    bda[1] = adapter >= XXEMUL_VIDEO_ADAPTER_EGA ? 0xf9u : 0u; /* feature bits and switches, as INT 10h/12h returns them */
    bda[2] = adapter == XXEMUL_VIDEO_ADAPTER_VGA ? 0x51u : 0u; /* VGA active, gray summing off, 400 lines */
    bda[3] = adapter == XXEMUL_VIDEO_ADAPTER_VGA ? 0x0bu : 0u; /* display combination index */
    /* An EGA/VGA card has its BIOS as an option ROM at C000:0000: the 55h AAh
     * signature, the length in 512-byte blocks, the entry point (here a far
     * return) and "IBM" at offset 1Eh. Programs look for the signature before
     * they ask INT 10h what the card is; a CGA/MDA machine has no ROM there. */
    {
        uint8_t *rom = emulator->region_data + 0xc0000u;
        memset(rom, 0, 0x22u);
        if (adapter >= XXEMUL_VIDEO_ADAPTER_EGA) {
            rom[0] = 0x55u;
            rom[1] = 0xaau;
            rom[2] = 0x40u;
            rom[3] = 0xcbu;
            memcpy(rom + 0x1eu, "IBM", 3u);
        }
    }
}

void xxemul_bios_initialize_timer(xxemul *emulator)
{
    uint8_t *memory = emulator->region_data;
    emulator->dos_pit0 = (xxemul_pit0){.reload = XXEMUL_BIOS_PIT_RELOAD, .clocks_left = XXEMUL_BIOS_PIT_RELOAD / 2u,
                                       .mode = 3u, .access = 3u, .output_high = 1u, .write_enabled = 1u};
    memcpy(memory + XXEMUL_BIOS_TIMER_PHYSICAL, bios_timer_code, sizeof(bios_timer_code));
    memory[XXEMUL_BIOS_USER_TIMER_PHYSICAL] = 0xcfu;
    memory[8u * 4u] = 0x00u;
    memory[8u * 4u + 1u] = 0x0au;
    memory[8u * 4u + 2u] = 0x00u;
    memory[8u * 4u + 3u] = 0xf0u;
    memory[0x1cu * 4u] = 0x80u;
    memory[0x1cu * 4u + 1u] = 0x0au;
    memory[0x1cu * 4u + 2u] = 0x00u;
    memory[0x1cu * 4u + 3u] = 0xf0u;
}

int xxemul_bios_timer_is_default(const xxemul *emulator)
{
    static const uint8_t vector[] = {0x00u, 0x0au, 0x00u, 0xf0u};
    static const uint8_t user_vector[] = {0x80u, 0x0au, 0x00u, 0xf0u};
    return emulator && emulator->dos_mode && emulator->region_address == 0u && emulator->region_size > XXEMUL_BIOS_USER_TIMER_PHYSICAL &&
           emulator->dos_pic_master_offset == 8u && memcmp(emulator->region_data + 8u * 4u, vector, sizeof(vector)) == 0 &&
           memcmp(emulator->region_data + XXEMUL_BIOS_TIMER_PHYSICAL, bios_timer_code, sizeof(bios_timer_code)) == 0 &&
           /* A virtual default-BIOS service cannot silently skip a guest INT1C
            * callback. Such requests remain pending until real-mode delivery. */
           memcmp(emulator->region_data + 0x1cu * 4u, user_vector, sizeof(user_vector)) == 0 && emulator->region_data[XXEMUL_BIOS_USER_TIMER_PHYSICAL] == 0xcfu;
}

const char *xxemul_dos_timer_label(const xxemul *emulator, uint64_t address, char *buffer, size_t capacity)
{
    if (!buffer || !capacity || address < XXEMUL_BIOS_TIMER_PHYSICAL || address > XXEMUL_BIOS_USER_TIMER_PHYSICAL) return NULL;
    unsigned offset = (unsigned)(address - XXEMUL_BIOS_TIMER_PHYSICAL);
    int user = address == XXEMUL_BIOS_USER_TIMER_PHYSICAL;
    if ((!user && offset >= sizeof(bios_timer_code)) || !xxemul_bios_timer_is_default(emulator)) return NULL;
    int n = user ? snprintf(buffer, capacity, "BIOS!INT1C") :
            offset ? snprintf(buffer, capacity, "BIOS!INT08+0x%X", offset) : snprintf(buffer, capacity, "BIOS!INT08");
    return n >= 0 && (size_t)n < capacity ? buffer : NULL;
}

static void bios_store_ticks(xxemul *emulator, uint32_t ticks)
{
    uint8_t *p = emulator->region_data + 0x46cu;
    unsigned i;
    for (i = 0; i < 4u; ++i) p[i] = (uint8_t)(ticks >> (i * 8u));
}

void xxemul_bios_service_timer(xxemul *emulator)
{
    uint32_t ticks = xxemul_dos_bios_ticks(emulator) + 1u;
    /* Bounded DPMI default-BIOS host service. The dispatcher has checked
     * ownership/IF/PIC/shadow/in-service and consumes this pending period;
     * this does not manufacture a protected interrupt frame or a second IRQ. */
    if (ticks >= 0x1800b0u) {
        ticks = 0;
        emulator->region_data[0x470u] = 1u;
    }
    bios_store_ticks(emulator, ticks);
}

static void bios_advance_clocks(xxemul *emulator, uint32_t clocks)
{
    if (!clocks || !emulator->dos_mode || emulator->region_address != 0u || emulator->region_size <= 0x470u) return;
    xxemul_pit0 *timer = &emulator->dos_pit0;
    /* The AdLib/OPL timers run off the same PIT clock, independent of PIT0. */
    xxemul_dos_opl_advance(emulator, clocks);
    xxemul_dos_rtc_advance(emulator, clocks);
    xxemul_dos_sb_advance(emulator, clocks);
    if (!timer->clocks_left) return; /* Awaiting the complete initial count. */
    while (clocks >= timer->clocks_left) {
        clocks -= timer->clocks_left;
        if (timer->mode == 3u) timer->output_high ^= 1u;
        if (timer->next_reload) {
            timer->reload = timer->next_reload;
            timer->next_reload = 0;
        }
        /* Mode 2 pulses low for the final clock. Mode 3 switches at each half
         * period, with an extra high clock for odd counts. Mode 2 rising edges
         * are handled at the whole-period boundary. */
        timer->clocks_left = timer->mode == 3u ? (timer->reload + timer->output_high) / 2u : timer->reload;
        if (timer->output_high) {
            /* The 8259 coalesces requests while masked, IF-clear or in service. */
            emulator->dos_irq0_pending = 1u;
        }
    }
    timer->clocks_left -= clocks;
}

static void bios_advance_instructions(xxemul *emulator, uint64_t instructions)
{
    const uint64_t parts = emulator->dos_clock_part + instructions * xxemul_dos_clock_step(emulator);
    emulator->dos_clock_part = (uint32_t)parts & (XXEMUL_DOS_CLOCK_ONE - 1u);
    emulator->dos_clock_total += parts >> 20;
    bios_advance_clocks(emulator, (uint32_t)(parts >> 20));
}

void xxemul_bios_advance_clock(xxemul *emulator)
{
    bios_advance_instructions(emulator, 1u);
}

/* The clocks that can pass before a counter at position reaches its end. */
static int quiet_clocks(uint64_t *clocks, uint64_t position, uint64_t end, uint64_t scale)
{
    if (position >= end) return 0;
    const uint64_t left = (end - 1u - position) / scale;
    if (left < *clocks) *clocks = left;
    return 1;
}

uint64_t xxemul_dos_quiet_instructions(const xxemul *emulator, uint64_t limit)
{
    const uint64_t step = xxemul_dos_clock_step(emulator);
    uint64_t clocks = UINT32_MAX, steps;
    const xxemul_dos_sb *sb = &emulator->dos_sb;

    if (!step || emulator->region_address != 0u || emulator->region_size <= 0x470u) return 0u;
    if (limit > 4096u) limit = 4096u;
    if (emulator->dos_pit0.clocks_left) (void)quiet_clocks(&clocks, 0u, emulator->dos_pit0.clocks_left, 1u);
    if (emulator->dos_cmos_init) {
        const uint8_t enabled = emulator->dos_cmos_ram[0x0bu];
        /* The once-per-second flags follow the host's time. */
        if ((enabled & 0x30u) || emulator->dos_rtc_last_sec < 0) return 0u;
        if (enabled & 0x40u) {
            const uint32_t period = xxemul_dos_rtc_period(emulator);
            if (period && !quiet_clocks(&clocks, emulator->dos_rtc_accum, period, 1u)) return 0u;
        }
    }
    if (sb->enabled && sb->playing) {
        if (!quiet_clocks(&clocks, 0u, sb->clocks_left, 1u) ||
            !quiet_clocks(&clocks, sb->dma_fraction, xxemul_dos_sb_sample_time(sb), UINT64_C(1000000))) return 0u;
    }
    steps = (((clocks + 1u) << 20) - 1u - emulator->dos_clock_part) / step;
    return steps < limit ? steps : limit;
}

void xxemul_dos_advance_quiet(xxemul *emulator, uint64_t instructions)
{
    if (emulator->audio || emulator->pc_speaker.reload) xxemul_dos_audio_advance(emulator, (uint32_t)xxemul_dos_clocks(emulator, instructions));
    bios_advance_instructions(emulator, instructions);
}

static uint16_t pit0_count(const xxemul_pit0 *timer)
{
    uint32_t count = timer->clocks_left;
    if (timer->mode == 3u && count) {
        if (timer->output_high && (timer->reload & 1u)) --count;
        count *= 2u;
    }
    return (uint16_t)count;
}

int xxemul_dos_pit0_in(xxemul *emulator, uint16_t port, uint8_t *value)
{
    if (port != 0x40u) return 0;
    xxemul_pit0 *timer = &emulator->dos_pit0;
    uint16_t count = timer->latch_valid ? timer->latched_count : pit0_count(timer);
    *value = (uint8_t)((timer->access == 2u || timer->read_high) ? count >> 8u : count);
    if (timer->access == 3u && !timer->read_high) timer->read_high = 1u;
    else timer->read_high = timer->latch_valid = 0u;
    return 1;
}

int xxemul_dos_pit0_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    xxemul_pit0 *timer = &emulator->dos_pit0;
    if (port == 0x43u && (value & 0xc0u) == 0) {
        uint8_t access = (uint8_t)((value >> 4u) & 3u);
        if (!access) {
            if (!timer->latch_valid) {
                timer->latched_count = pit0_count(timer);
                timer->latch_valid = 1u;
                timer->read_high = 0u;
            }
            return 1;
        }
        uint8_t mode = (uint8_t)((value >> 1u) & 7u);
        if (mode >= 6u) mode = (uint8_t)(mode - 4u);
        /* Keep the established timer running for control words outside the
         * binary periodic subset. Their writes must not change its divisor. */
        timer->write_enabled = (value & 1u) == 0 && (mode == 2u || mode == 3u);
        if (timer->write_enabled) {
            timer->access = access;
            timer->mode = mode;
            timer->output_high = 1u;
            timer->clocks_left = timer->next_reload = 0u;
            timer->write_high = timer->read_high = timer->latch_valid = 0u;
        }
        return 1;
    }
    if (port != 0x40u) return 0;
    if (!timer->write_enabled) return 1;
    if (timer->access == 3u && !timer->write_high) {
        timer->write_low = value;
        timer->write_high = 1u;
        return 1;
    }
    uint32_t count = timer->access == 1u ? value : (uint32_t)value << 8u;
    if (timer->access == 3u) count |= timer->write_low;
    timer->write_high = 0u;
    if (!count) count = XXEMUL_BIOS_PIT_RELOAD;
    if (count == 1u) count = 2u; /* A count of 1 is invalid in modes 2 and 3. */
    if (timer->clocks_left) timer->next_reload = count;
    else {
        timer->reload = count;
        timer->clocks_left = timer->mode == 3u ? (count + 1u) / 2u : count;
    }
    return 1;
}

static uint8_t xxemul_bios_ah(const xxemul *emulator)
{
    return (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RAX] >> 8);
}

static void xxemul_bios_set_ax(xxemul *emulator, uint16_t value)
{
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, value);
}
static void xxemul_bios_set_ah(xxemul *emulator, uint8_t value);
static void xxemul_bios_set_bl(xxemul *emulator, uint8_t value)
{
    emulator->x86.gpr[XXEMUL_X86_RBX] =
        (emulator->x86.gpr[XXEMUL_X86_RBX] & ~UINT64_C(0xff)) | (uint64_t)value;
}

/* EGA Register Interface (INT 10h AH=F0h-FAh), the service the Microsoft mouse
 * driver (and EGA.SYS) adds so programs can read the EGA's write-only registers.
 * Programs that draw their own cursor refuse to start without it. Groups in DX:
 * 00h CRTC, 08h sequencer, 10h graphics, 18h attribute, 20h misc output,
 * 28h feature control. */
static uint8_t xxemul_ega_ri_read(xxemul *emulator, uint16_t group, uint8_t index)
{
    uint8_t value = 0u;
    switch (group) {
        case 0x00u: xxemul_vga_port_out(emulator, 0x3d4u, index); xxemul_vga_port_in(emulator, 0x3d5u, &value); break;
        case 0x08u: xxemul_vga_port_out(emulator, 0x3c4u, index); xxemul_vga_port_in(emulator, 0x3c5u, &value); break;
        case 0x10u: xxemul_vga_port_out(emulator, 0x3ceu, index); xxemul_vga_port_in(emulator, 0x3cfu, &value); break;
        case 0x18u:
            xxemul_vga_port_in(emulator, 0x3dau, &value);
            xxemul_vga_port_out(emulator, 0x3c0u, (uint8_t)(index | 0x20u));
            value = 0u;
            xxemul_vga_port_in(emulator, 0x3c1u, &value);
            break;
        case 0x20u: xxemul_vga_port_in(emulator, 0x3ccu, &value); break;
        default: break;
    }
    return value;
}

static void xxemul_ega_ri_write(xxemul *emulator, uint16_t group, uint8_t index, uint8_t value)
{
    uint8_t scratch = 0u;
    switch (group) {
        case 0x00u: xxemul_vga_port_out(emulator, 0x3d4u, index); xxemul_vga_port_out(emulator, 0x3d5u, value); break;
        case 0x08u: xxemul_vga_port_out(emulator, 0x3c4u, index); xxemul_vga_port_out(emulator, 0x3c5u, value); break;
        case 0x10u: xxemul_vga_port_out(emulator, 0x3ceu, index); xxemul_vga_port_out(emulator, 0x3cfu, value); break;
        case 0x18u:
            xxemul_vga_port_in(emulator, 0x3dau, &scratch);
            xxemul_vga_port_out(emulator, 0x3c0u, (uint8_t)(index & 0x1fu));
            xxemul_vga_port_out(emulator, 0x3c0u, value);
            xxemul_vga_port_in(emulator, 0x3dau, &scratch);
            xxemul_vga_port_out(emulator, 0x3c0u, 0x20u);
            break;
        case 0x20u: xxemul_vga_port_out(emulator, 0x3c2u, value); break;
        default: break;
    }
}

static void xxemul_bios_ega_register_interface(xxemul *emulator, uint8_t function)
{
    uint16_t group = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t bx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t cx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t es = emulator->x86.segment[XXEMUL_X86_ES];
    unsigned i;
    switch (function) {
        case 0xf0u: /* read one register: BL = index (or unused for single registers) -> BL */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, (uint16_t)((bx & 0xff00u) | xxemul_ega_ri_read(emulator, group, (uint8_t)bx)));
            break;
        case 0xf1u: /* write one register: BL = index, BH = value (single registers: BL = value) */
            if (group >= 0x20u) xxemul_ega_ri_write(emulator, group, 0u, (uint8_t)bx);
            else xxemul_ega_ri_write(emulator, group, (uint8_t)bx, (uint8_t)(bx >> 8u));
            break;
        case 0xf2u: /* read range: CH = first, CL = count, ES:BX = buffer */
        case 0xf3u: /* write range */
            for (i = 0u; i < (cx & 0xffu); ++i) {
                uint32_t at = xxemul_dos_guest_address(emulator, es, (uint16_t)(bx + i));
                if (at >= emulator->region_size) break;
                if (function == 0xf2u) emulator->region_data[at] = xxemul_ega_ri_read(emulator, group, (uint8_t)((cx >> 8u) + i));
                else xxemul_ega_ri_write(emulator, group, (uint8_t)((cx >> 8u) + i), emulator->region_data[at]);
            }
            break;
        case 0xf4u: /* read set: CX records at ES:BX of {word group, byte index, byte value} */
        case 0xf5u: /* write set */
            for (i = 0u; i < cx; ++i) {
                uint32_t at = xxemul_dos_guest_address(emulator, es, (uint16_t)(bx + i * 4u));
                uint16_t record_group;
                if ((uint64_t)at + 3u >= emulator->region_size) break;
                record_group = (uint16_t)(emulator->region_data[at] | (emulator->region_data[at + 1u] << 8u));
                if (function == 0xf4u) emulator->region_data[at + 3u] = xxemul_ega_ri_read(emulator, record_group, emulator->region_data[at + 2u]);
                else xxemul_ega_ri_write(emulator, record_group, emulator->region_data[at + 2u], emulator->region_data[at + 3u]);
            }
            break;
        case 0xfau: { /* interrogate driver: ES:BX -> version bytes, BX != 0 means present */
            uint8_t *rom = emulator->region_data + (XXEMUL_DOS_ROM_SEGMENT << 4u);
            rom[0x12u] = 2u;
            rom[0x13u] = 0u;
            emulator->x86.segment[XXEMUL_X86_ES] = XXEMUL_DOS_ROM_SEGMENT;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0x12u);
            break;
        }
        default: break; /* F6h revert to defaults, F7h define defaults: nothing to keep */
    }
}

static xxemul_status xxemul_bios_video_service(xxemul *emulator);

/* The services work on the emulator's cursor fields; the BIOS data area holds
 * the cursor a program sees and may have changed itself. */
static xxemul_status xxemul_bios_video(xxemul *emulator)
{
    xxemul_status status;
    xxemul_video_cursor_load(emulator);
    status = xxemul_bios_video_service(emulator);
    xxemul_video_cursor_store(emulator);
    return status;
}

static xxemul_status xxemul_bios_video_service(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    xxemul_status status;
    uint16_t count;
    uint16_t index;
    uint16_t x;
    uint16_t y;
    size_t cell;
    uint8_t character;

    if (function >= 0xf0u && function <= 0xfau && function != 0xf8u && function != 0xf9u) {
        xxemul_bios_ega_register_interface(emulator, function);
        return XXEMUL_STATUS_OK;
    }
    switch (function) {
        case 0x00u:
            status = xxemul_video_set_mode(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]);
            if (status != XXEMUL_STATUS_OK) return status;
            emulator->region_data[0x449u] = emulator->video_mode;
            emulator->region_data[0x44au] = (uint8_t)xxemul_video_text_columns(emulator->video_mode);
            emulator->region_data[0x44bu] = 0u;
            emulator->region_data[0x463u] = emulator->video_mode == 7u ? 0xb4u : 0xd4u;
            emulator->region_data[0x464u] = 3u;
            {
                const uint8_t mode = emulator->video_mode;
                const unsigned height = mode == 0x0fu || mode == 0x10u                                         ? 14u
                                        : mode <= 3u || mode == 7u || mode == 0x11u || mode == 0x12u ? 16u
                                                                                                                : 8u;
                emulator->region_data[0x484u] = mode == 0x11u || mode == 0x12u ? 29u : 24u;
                emulator->region_data[0x485u] = bios_select_font(emulator, height);
            }
            return XXEMUL_STATUS_OK;
        case 0x02u:
            /* BH = display page: another page's cursor is only kept in the BIOS data area. */
            if (((emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u) & 7u) != (emulator->region_data[0x462u] & 7u) && (emulator->x86.gpr[XXEMUL_X86_RBX] & 0xf800u) == 0u) {
                uint8_t *slot = emulator->region_data + 0x450u + ((emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u) & 7u) * 2u;
                slot[0] = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
                slot[1] = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RDX] >> 8u);
                return XXEMUL_STATUS_OK;
            }
            emulator->cursor_row = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RDX] >> 8);
            emulator->cursor_column = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (emulator->cursor_row >= 25u) {
                emulator->cursor_row = 24u;
            }
            if (emulator->cursor_column >= xxemul_video_text_columns(emulator->video_mode)) {
                emulator->cursor_column = (uint8_t)(xxemul_video_text_columns(emulator->video_mode) - 1u);
            }
            return XXEMUL_STATUS_OK;
        case 0x03u:
            if (((emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u) & 0xffu) < 8u) {
                const uint8_t *slot = emulator->region_data + 0x450u + ((emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u) & 7u) * 2u;
                xxemul_video_cursor_store(emulator);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)(((uint16_t)slot[1] << 8) | slot[0]));
            } else
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)(((uint16_t)emulator->cursor_row << 8) | emulator->cursor_column));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 0x0607u);
            return XXEMUL_STATUS_OK;
        case 0x05u: {
            /* Select active display page. In EGA/VGA graphics modes this flips the
             * CRTC display start to the page the program drew to (a game draws to
             * page 1 then shows it); without it the screen stays on the empty page 0. */
            unsigned page = (unsigned)((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]) & 0x07u;
            unsigned page_size = 0u;
            switch (emulator->video_mode) {
                case 0x0du: page_size = 0x2000u; break; /* 320x200x16 */
                case 0x0eu: page_size = 0x4000u; break; /* 640x200x16 */
                case 0x0fu: case 0x10u: page_size = 0x8000u; break; /* 640x350x16 */
                default: page_size = 0u; break; /* text pages / single-page modes */
            }
            xxemul_video_cursor_store(emulator);
            emulator->region_data[0x462u] = (uint8_t)page; /* BDA active page */
            xxemul_video_cursor_load(emulator);
            if (page_size) xxemul_vga_set_display_start(emulator, page * page_size);
            return XXEMUL_STATUS_OK;
        }
        case 0x06u:
        case 0x07u:
            if (xxemul_video_is_text(emulator->video_mode)) {
                xxemul_video_scroll_text(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX],
                                         (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX], (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u), function == 0x07u);
            } else {
                /* Planar graphics: BH is the fill color of the vacated rows. */
                xxemul_video_scroll_graphics(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX],
                                             (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX], (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u), function == 0x07u);
            }
            return XXEMUL_STATUS_OK;
        case 0x08u: {
            /* Read the character (AL) and attribute (AH) at the cursor. */
            uint8_t attribute = 0u;
            character = xxemul_video_read_char(emulator, &attribute);
            xxemul_bios_set_ax(emulator, (uint16_t)(((uint16_t)attribute << 8u) | character));
            return XXEMUL_STATUS_OK;
        }
        case 0x13u: {
            /* Write a string: ES:BP = text, CX = characters, DH/DL = position, BL = attribute.
             * AL bit 0 leaves the cursor after the text; bit 1 means the text holds
             * character/attribute pairs. */
            const uint8_t mode_bits = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            const uint16_t segment = emulator->x86.segment[XXEMUL_X86_ES];
            const uint8_t old_row = emulator->cursor_row, old_column = emulator->cursor_column;
            uint8_t attribute = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBP];
            if (mode_bits > 3u) return XXEMUL_STATUS_OK;
            y = (uint16_t)((emulator->x86.gpr[XXEMUL_X86_RDX] >> 8u) & 0xffu);
            x = (uint16_t)(emulator->x86.gpr[XXEMUL_X86_RDX] & 0xffu);
            if (y < 25u) {
                const unsigned columns = xxemul_video_text_columns(emulator->video_mode);
                emulator->cursor_row = (uint8_t)y;
                emulator->cursor_column = (uint8_t)(x < columns ? x : columns - 1u);
            }
            xxemul_video_cursor_store(emulator);
            count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
            for (index = 0u; index < count; ++index) {
                uint64_t at = xxemul_dos_guest_address(emulator, segment, offset++);
                if (at >= emulator->region_size) break;
                character = emulator->region_data[at];
                if (mode_bits & 2u) {
                    at = xxemul_dos_guest_address(emulator, segment, offset++);
                    if (at >= emulator->region_size) break;
                    attribute = emulator->region_data[at];
                }
                xxemul_video_write_char(emulator, character, attribute);
            }
            if (!(mode_bits & 1u)) {
                emulator->cursor_row = old_row;
                emulator->cursor_column = old_column;
            }
            return XXEMUL_STATUS_OK;
        }
        case 0x09u:
        case 0x0au:
            character = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
            if (!xxemul_video_is_text(emulator->video_mode)) {
                /* Graphics modes paint glyphs in color BL; the run stops at the row end. */
                const unsigned columns = xxemul_video_text_columns(emulator->video_mode);
                for (index = 0u; index < count && emulator->cursor_column + (unsigned)index < columns; ++index) {
                    xxemul_video_draw_char(emulator, emulator->cursor_row, emulator->cursor_column + (unsigned)index, character,
                                           (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX]);
                }
                return XXEMUL_STATUS_OK;
            }
            cell = (size_t)emulator->cursor_row * xxemul_video_text_columns(emulator->video_mode) + emulator->cursor_column;
            for (index = 0u; index < count && cell < (size_t)xxemul_video_text_columns(emulator->video_mode) * 25u; ++index, ++cell) {
                size_t address = xxemul_video_text_base(emulator->video_mode) + cell * 2u;
                emulator->region_data[address] = character;
                if (function == 0x09u) {
                    emulator->region_data[address + 1u] = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX];
                }
            }
            return XXEMUL_STATUS_OK;
        case 0x0cu:
        case 0x0du:
            x = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
            y = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            character = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            status = xxemul_video_pixel(emulator, x, y, &character, function == 0x0cu);
            if (status == XXEMUL_STATUS_OK && function == 0x0du) {
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | character;
            }
            return status;
        case 0x0eu:
            /* In a graphics mode BL is the color of the character. */
            if (xxemul_video_is_text(emulator->video_mode)) xxemul_video_putc(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]);
            else xxemul_video_teletype(emulator, 1, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX], (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX]);
            return XXEMUL_STATUS_OK;
        case 0x10u: {
            /* Palette / DAC register functions. In the 16-color modes a pel goes
             * through the attribute controller's palette registers (00h-09h,
             * 13h, 1Ah) and then the 256-entry DAC (10h-17h); the 256-color
             * mode uses the DAC alone. 6-bit components are expanded to 8 bits
             * exactly as the 3C9h DAC port write does. */
            uint8_t sub = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            xxemul_vga_dac *dac = xxemul_vga_dac_state(emulator);
            uint8_t *attribute = emulator->vga_attribute.registers;
            const uint8_t bl = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            const uint8_t bh = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u);
            /* 1007h-1009h exist only in a VGA BIOS: programs tell VGA from EGA by a
             * changed BH after AX=1008h (an EGA BIOS leaves it as it was). */
            if (sub >= 0x07u && sub <= 0x09u && emulator->machine_profile.video_adapter != XXEMUL_VIDEO_ADAPTER_VGA) return XXEMUL_STATUS_OK;
            if (sub == 0x00u) {
                /* Set one register: BL = palette register (11h = overscan), BH = value. */
                if (bl <= 0x14u) attribute[bl] = bh;
            } else if (sub == 0x01u) {
                attribute[0x11] = bh;
            } else if (sub == 0x02u || sub == 0x09u) {
                /* ES:DX -> 16 palette registers and the overscan register. */
                uint64_t base = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
                for (unsigned i = 0; i < 17u && base + i < emulator->region_size; ++i) {
                    uint8_t *reg = &attribute[i < 16u ? i : 0x11u];
                    if (sub == 0x02u) *reg = emulator->region_data[base + i];
                    else emulator->region_data[base + i] = *reg;
                }
            } else if (sub == 0x03u) {
                /* BL = 1: bit 7 of a text attribute blinks; BL = 0: it is background intensity. */
                attribute[0x10] = (uint8_t)((attribute[0x10] & ~0x08u) | ((bl & 1u) << 3u));
            } else if (sub == 0x07u || sub == 0x08u) {
                const uint8_t value = sub == 0x08u ? attribute[0x11] : bl <= 0x14u ? attribute[bl] : 0u;
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, (uint16_t)(((uint16_t)value << 8u) | bl));
            } else if (sub == 0x13u) {
                /* Color page: BL = 0 selects the paging mode (BH = 1: 16 pages of
                 * 16 registers), BL = 1 selects the page BH. */
                if (bl == 0u) {
                    attribute[0x10] = (uint8_t)((attribute[0x10] & ~0x80u) | ((bh & 1u) << 7u));
                } else if (bl == 1u) {
                    attribute[0x14] = (uint8_t)((attribute[0x10] & 0x80u) ? (bh & 0x0fu) : ((bh & 3u) << 2u));
                }
            } else if (sub == 0x10u) {
                unsigned idx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffu;
                uint8_t r = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RDX] >> 8);
                uint8_t g = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RCX] >> 8);
                uint8_t b = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                dac->colors[idx] = xxemul_dac_rgb6(r, g, b);
            } else if (sub == 0x12u) {
                unsigned start = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffu;
                unsigned n = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                uint64_t base = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
                for (unsigned i = 0; i < n && start + i < 256u; ++i) {
                    uint64_t at = base + (uint64_t)i * 3u;
                    if (at + 2u >= emulator->region_size) break;
                    dac->colors[start + i] = xxemul_dac_rgb6(emulator->region_data[at], emulator->region_data[at + 1u], emulator->region_data[at + 2u]);
                }
            } else if (sub == 0x15u) {
                unsigned idx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffu;
                uint32_t c = dac->colors[idx];
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)((((c >> 16) & 0xffu) * 63u + 127u) / 255u) << 8);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, (uint16_t)(((((c >> 8) & 0xffu) * 63u + 127u) / 255u) << 8) | (uint16_t)(((c & 0xffu) * 63u + 127u) / 255u));
            } else if (sub == 0x17u) {
                unsigned start = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffu;
                unsigned n = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                uint64_t base = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
                for (unsigned i = 0; i < n && start + i < 256u; ++i) {
                    uint64_t at = base + (uint64_t)i * 3u;
                    if (at + 2u >= emulator->region_size) break;
                    uint32_t c = dac->colors[start + i];
                    emulator->region_data[at] = (uint8_t)((((c >> 16) & 0xffu) * 63u + 127u) / 255u);
                    emulator->region_data[at + 1u] = (uint8_t)((((c >> 8) & 0xffu) * 63u + 127u) / 255u);
                    emulator->region_data[at + 2u] = (uint8_t)(((c & 0xffu) * 63u + 127u) / 255u);
                }
            } else if (sub == 0x1au) {
                /* BL = paging mode, BH = current color page. */
                const unsigned paging = (attribute[0x10] >> 7u) & 1u;
                const unsigned page = paging ? (attribute[0x14] & 0x0fu) : ((attribute[0x14] >> 2u) & 3u);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, (uint16_t)((page << 8u) | paging));
            }
            /* 1Bh (gray-scale summing): accepted, not modeled. */
            return XXEMUL_STATUS_OK;
        }
        case 0x0fu:
            xxemul_bios_set_ax(emulator, (uint16_t)(xxemul_video_text_columns(emulator->video_mode) << 8) | emulator->video_mode);
            emulator->x86.gpr[XXEMUL_X86_RBX] &= ~UINT64_C(0xff00);
            return XXEMUL_STATUS_OK;
        case 0x11u: {
            /* Character generator: only the font pointers; the text renderer has one fixed font. */
            const uint8_t sub = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            const uint16_t es = emulator->x86.segment[XXEMUL_X86_ES], bp = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBP];
            uint8_t *memory = emulator->region_data;
            if (sub == 0x20u || sub == 0x21u) {
                uint8_t *entry = memory + (sub == 0x20u ? 0x1fu : 0x43u) * 4u;
                if (sub == 0x21u) memory[0x485u] = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                bios_store_word(entry, bp);
                bios_store_word(entry + 2u, es);
            } else if ((sub & 0xefu) == 0x00u) {
                /* Load a user text font: ES:BP = glyphs, CX = count, DX = first
                 * character, BL = font block, BH = bytes per character. */
                const unsigned count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX] > 256u ? 256u : (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                const unsigned height = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u);
                const uint64_t at = xxemul_dos_guest_address(emulator, es, bp);
                if (at + (uint64_t)count * height <= emulator->region_size) {
                    xxemul_vga_load_text_font(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 7u, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX],
                                              count, height, memory + at);
                }
            } else if ((sub & 0xefu) == 0x01u || (sub & 0xefu) == 0x02u || (sub & 0xefu) == 0x04u) {
                /* Load a ROM font into block BL: back to the built-in glyphs. */
                xxemul_vga_load_text_font(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 7u, 0u, 256u, 16u, NULL);
            } else if (sub == 0x03u) {
                /* Character map select: BL goes to sequencer register 3. */
                (void)xxemul_vga_port_out(emulator, 0x3c4u, 3u);
                (void)xxemul_vga_port_out(emulator, 0x3c5u, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX]);
            } else if (sub >= 0x22u && sub <= 0x24u) {
                memory[0x485u] = bios_select_font(emulator, sub == 0x22u ? 14u : sub == 0x23u ? 8u : 16u);
            } else if (sub == 0x30u) {
                static const uint16_t fonts[] = {0u, 0u, XXEMUL_DOS_FONT_8X14_OFFSET, XXEMUL_DOS_FONT_8X8_OFFSET, XXEMUL_DOS_FONT_8X8_HIGH_OFFSET,
                                                 XXEMUL_DOS_FONT_8X14_OFFSET, XXEMUL_DOS_FONT_8X16_OFFSET, XXEMUL_DOS_FONT_8X16_OFFSET};
                const uint8_t selection = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u);
                uint16_t segment = XXEMUL_DOS_ROM_SEGMENT, offset;
                if (selection >= sizeof(fonts) / sizeof(fonts[0])) return XXEMUL_STATUS_OK;
                offset = fonts[selection];
                if (selection < 2u) {
                    const uint8_t *entry = memory + (selection ? 0x43u : 0x1fu) * 4u;
                    offset = (uint16_t)(entry[0] | ((uint16_t)entry[1] << 8u));
                    segment = (uint16_t)(entry[2] | ((uint16_t)entry[3] << 8u));
                }
                if (emulator->mode != XXEMUL_MODE_X86_16 || (emulator->dos_cr0 & 1u)) return XXEMUL_STATUS_OK;
                if (xxemul_x86_load_segment(emulator, XXEMUL_X86_ES, segment) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_OK;
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBP, offset);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, memory[0x485u]);
                emulator->x86.gpr[XXEMUL_X86_RDX] = (emulator->x86.gpr[XXEMUL_X86_RDX] & ~UINT64_C(0xff)) | memory[0x484u];
            }
            return XXEMUL_STATUS_OK;
        }
        case 0x12u:
            /* VGA/EGA alternate-function select. BL=10h returns adapter info so
             * programs detect the graphics card from the machine profile. */
            if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX] == 0x10u &&
                emulator->machine_profile.video_adapter >= XXEMUL_VIDEO_ADAPTER_EGA) {
                /* BH=0 color mode, BL=3 (256 KiB on board). CH=0Fh feature bits,
                 * CL=9 switch settings (enhanced color display): the values a VGA
                 * BIOS and DOSBox report (BDA 40:88h = F9h). Detection code
                 * requires CL=9 before it accepts the 350-line EGA modes. */
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0x0003u);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 0x0f09u);
            }
            return XXEMUL_STATUS_OK;
        case 0x1au:
            /* Read display combination code. AL=1Ah marks the call supported;
             * BL is the active display, BH the alternate (none). */
            if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] == 0u) {
                static const uint8_t combination[] = {0x01u, 0x02u, 0x04u, 0x08u}; /* MDA, CGA, EGA+color, VGA+color */
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | 0x1au;
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, combination[emulator->machine_profile.video_adapter]);
            }
            return XXEMUL_STATUS_OK;
        case 0x1bu: {
            /* Return VGA functionality/state information: fill the 64-byte block
             * at ES:DI and mark the call supported (AL=1Bh). This is a VGA-only
             * BIOS call, so games use a non-empty result to confirm a real VGA
             * adapter (e.g. scanning the block for any non-zero byte). */
            static const uint8_t combination[] = {0x01u, 0x02u, 0x04u, 0x08u};
            uint64_t at = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI]);
            if (at + 64u <= emulator->region_size) {
                uint8_t *b = &emulator->region_data[at];
                for (unsigned i = 0; i < 64u; ++i) b[i] = 0u;
                /* 00h: far pointer to the VGA static functionality table. */
                b[0] = (uint8_t)XXEMUL_DOS_VGA_FUNC_TABLE_OFFSET;
                b[1] = (uint8_t)(XXEMUL_DOS_VGA_FUNC_TABLE_OFFSET >> 8u);
                b[2] = (uint8_t)(XXEMUL_DOS_ROM_SEGMENT & 0xffu);
                b[3] = (uint8_t)(XXEMUL_DOS_ROM_SEGMENT >> 8u);
                b[4] = (uint8_t)emulator->video_mode;/* current video mode */
                b[5] = 80u;                          /* text columns */
                b[0x22] = 24u;                       /* rows - 1 */
                b[0x23] = 16u;                       /* character scan-line height */
                b[0x25] = combination[emulator->machine_profile.video_adapter]; /* active display combination */
                b[0x29] = 8u;                        /* display pages */
                b[0x2a] = 2u;                        /* scan lines: 2 = 400 */
                b[0x31] = 3u;                        /* 256 KiB of video memory */
            }
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | 0x1bu;
            return XXEMUL_STATUS_OK;
        }
        case 0x4fu: { /* VESA VBE. */
            static const struct { uint16_t mode, w, h; uint8_t bpp; } vbe_modes[] = {
                {0x100u, 640u, 400u, 8u}, {0x101u, 640u, 480u, 8u},
                {0x103u, 800u, 600u, 8u}, {0x105u, 1024u, 768u, 8u},
                {0x110u, 640u, 480u, 15u}, {0x111u, 640u, 480u, 16u},
                {0x113u, 800u, 600u, 15u}, {0x114u, 800u, 600u, 16u},
            };
            unsigned subfn = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            uint64_t at = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_ES],
                                              (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI]);
            switch (subfn) {
                case 0x00u: { /* Get controller info -> VbeInfoBlock at ES:DI. */
                    uint16_t di = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI];
                    uint16_t es = emulator->x86.segment[XXEMUL_X86_ES];
                    if (at + 512u > emulator->region_size) { xxemul_bios_set_ax(emulator, 0x014fu); return XXEMUL_STATUS_OK; }
                    uint8_t *b = &emulator->region_data[at];
                    /* The block is 512 bytes only when the caller wrote "VBE2" into it. A VBE 1.x caller gives 256
                     * bytes (Descent allocates exactly that in DOS memory), so the mode list and the OEM string
                     * then go into the reserved part of those 256 bytes and nothing behind them is written. */
                    unsigned size = memcmp(b, "VBE2", 4u) == 0 ? 512u : 256u;
                    unsigned i, list = size == 512u ? 0x100u : 0x22u, oem = 0x80u; /* both live inside the block */
                    for (i = 0u; i < size; ++i) b[i] = 0u;
                    memcpy(b, "VESA", 4u);                  /* signature */
                    b[4] = 0x00u; b[5] = 0x02u;             /* VBE 2.0 */
                    b[6] = (uint8_t)(di + oem); b[7] = (uint8_t)((di + oem) >> 8u); b[8] = (uint8_t)es; b[9] = (uint8_t)(es >> 8u); /* OemStringPtr */
                    b[0x0eu] = (uint8_t)(di + list); b[0x0fu] = (uint8_t)((di + list) >> 8u); b[0x10u] = (uint8_t)es; b[0x11u] = (uint8_t)(es >> 8u); /* VideoModePtr */
                    b[0x12u] = 0x40u; b[0x13u] = 0x00u;     /* TotalMemory = 0x40 * 64 KiB = 4 MiB */
                    memcpy(b + oem, "xxemul VBE", 11u);
                    for (i = 0u; i < sizeof vbe_modes / sizeof vbe_modes[0]; ++i) {
                        b[list + i * 2u] = (uint8_t)vbe_modes[i].mode;
                        b[list + i * 2u + 1u] = (uint8_t)(vbe_modes[i].mode >> 8u);
                    }
                    b[list + i * 2u] = 0xffu; b[list + i * 2u + 1u] = 0xffu; /* terminator */
                    xxemul_bios_set_ax(emulator, 0x004fu);
                    return XXEMUL_STATUS_OK;
                }
                case 0x01u: { /* Get mode info -> 256-byte ModeInfoBlock at ES:DI for mode CX. */
                    uint16_t mode = (uint16_t)(emulator->x86.gpr[XXEMUL_X86_RCX] & 0x1ffu);
                    unsigned i; const uint8_t *found = NULL; uint16_t w = 0u, h = 0u; uint8_t bpp = 0u;
                    for (i = 0u; i < sizeof vbe_modes / sizeof vbe_modes[0]; ++i)
                        if (vbe_modes[i].mode == mode) { w = vbe_modes[i].w; h = vbe_modes[i].h; bpp = vbe_modes[i].bpp; found = (const uint8_t *)1; break; }
                    if (!found || at + 256u > emulator->region_size) { xxemul_bios_set_ax(emulator, 0x014fu); return XXEMUL_STATUS_OK; }
                    {
                        uint8_t *b = &emulator->region_data[at];
                        uint32_t pitch = (uint32_t)w * ((bpp + 7u) / 8u);
                        for (i = 0u; i < 256u; ++i) b[i] = 0u;
                        b[0] = 0x9bu; b[1] = 0x00u;         /* attrs: supported|color|graphics|not-VGA-compat (windowed) */
                        b[2] = 0x07u; b[3] = 0x00u;         /* WinA readable/writable/relocatable */
                        b[4] = 0x40u; b[5] = 0x00u;         /* granularity 64 KiB */
                        b[6] = 0x40u; b[7] = 0x00u;         /* window size 64 KiB */
                        b[8] = 0x00u; b[9] = 0xa0u;         /* WinA segment 0xA000 */
                        b[0x10u] = (uint8_t)pitch; b[0x11u] = (uint8_t)(pitch >> 8u); /* BytesPerScanLine */
                        b[0x12u] = (uint8_t)w; b[0x13u] = (uint8_t)(w >> 8u);
                        b[0x14u] = (uint8_t)h; b[0x15u] = (uint8_t)(h >> 8u);
                        b[0x16u] = 8u; b[0x17u] = 16u;      /* char cell */
                        b[0x18u] = 1u;                      /* planes */
                        b[0x19u] = bpp;
                        b[0x1au] = 1u;                      /* banks */
                        b[0x1bu] = (bpp <= 8u) ? 4u : 6u;   /* memory model: packed / direct color */
                        b[0x1cu] = 0x40u;                   /* bank size 64 KiB */
                        b[0x1du] = 1u;                      /* image pages */
                        if (bpp == 15u) { b[0x1fu] = 5u; b[0x20u] = 10u; b[0x21u] = 5u; b[0x22u] = 5u; b[0x23u] = 5u; b[0x24u] = 0u; b[0x25u] = 1u; b[0x26u] = 15u; }
                        else if (bpp == 16u) { b[0x1fu] = 5u; b[0x20u] = 11u; b[0x21u] = 6u; b[0x22u] = 5u; b[0x23u] = 5u; b[0x24u] = 0u; b[0x25u] = 5u; b[0x26u] = 0u; }
                        xxemul_bios_set_ax(emulator, 0x004fu);
                    }
                    return XXEMUL_STATUS_OK;
                }
                case 0x02u: { /* Set mode (BX; bit14 = LFB, bit15 = no clear). */
                    uint16_t mode = (uint16_t)(emulator->x86.gpr[XXEMUL_X86_RBX] & 0x1ffu);
                    unsigned i; int ok = 0;
                    for (i = 0u; i < sizeof vbe_modes / sizeof vbe_modes[0]; ++i)
                        if (vbe_modes[i].mode == mode) { ok = 1; break; }
                    if (ok) { emulator->dos_vbe_mode = mode; emulator->dos_vbe_bank = 0u; }
                    xxemul_bios_set_ax(emulator, (uint16_t)(ok ? 0x004fu : 0x014fu));
                    return XXEMUL_STATUS_OK;
                }
                case 0x03u: /* Get current mode. */
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, emulator->dos_vbe_mode);
                    xxemul_bios_set_ax(emulator, 0x004fu);
                    return XXEMUL_STATUS_OK;
                case 0x05u: /* Window control: BH=0 set / BH=1 get window A (DX = bank). */
                    if ((uint8_t)(emulator->x86.gpr[XXEMUL_X86_RBX] >> 8u) == 0u)
                        emulator->dos_vbe_bank = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
                    else
                        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, emulator->dos_vbe_bank);
                    xxemul_bios_set_ax(emulator, 0x004fu);
                    return XXEMUL_STATUS_OK;
                default:
                    xxemul_bios_set_ax(emulator, 0x004fu); /* Report success for unmodelled VBE calls. */
                    return XXEMUL_STATUS_OK;
            }
        }
        default:
            /* Unknown video sub-function: ignore silently. */
            return XXEMUL_STATUS_OK;
    }
}
static xxemul_status xxemul_bios_keyboard(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    uint16_t key;

    switch (function) {
        case 0x00u:
        case 0x10u:
            if (emulator->key_count == 0u) {
                return XXEMUL_STATUS_INPUT_REQUIRED;
            }
            key = emulator->key_queue[emulator->key_head];
            emulator->key_head = (uint8_t)((emulator->key_head + 1u) % 32u);
            --emulator->key_count;
            xxemul_bios_set_ax(emulator, key);
            return XXEMUL_STATUS_OK;
        case 0x01u:
        case 0x11u:
            xxemul_dos_bios_peek_key(emulator);
            return XXEMUL_STATUS_OK;
        case 0x02u:
            xxemul_bios_set_ax(emulator, (uint16_t)((emulator->x86.gpr[XXEMUL_X86_RAX] & 0xff00u) | emulator->region_data[0x417u]));
            return XXEMUL_STATUS_OK;
        case 0x12u: {
            uint16_t extended = (uint16_t)((emulator->region_data[0x418u] & 3u) | ((emulator->dos_hid_modifiers & 0x10u) >> 2u) |
                                           ((emulator->dos_hid_modifiers & 0x40u) >> 3u));
            xxemul_bios_set_ax(emulator, (uint16_t)((extended << 8u) | emulator->region_data[0x417u]));
            return XXEMUL_STATUS_OK;
        }
        default:
            /* Unknown keyboard sub-function: ignore. */
            return XXEMUL_STATUS_OK;
    }
}

/* ---- LIM EMS 4.0 expanded memory (INT 67h) ------------------------------- */

/* Copy the frame slot back to its EMS page, then window a new page into it. */
static void xxemul_ems_window(xxemul *emulator, unsigned slot, int32_t global_page)
{
    xxemul_dos_ems *ems = emulator->dos_ems;
    uint64_t frame = (uint64_t)ems->frame_seg * 16u + (uint64_t)slot * XXEMUL_EMS_PAGE_SIZE;
    if (frame + XXEMUL_EMS_PAGE_SIZE > emulator->region_size) return;
    if (ems->phys_page[slot] == global_page) return;
    if (ems->phys_page[slot] >= 0)
        memcpy(ems->mem + (size_t)ems->phys_page[slot] * XXEMUL_EMS_PAGE_SIZE,
               emulator->region_data + frame, XXEMUL_EMS_PAGE_SIZE);
    if (global_page >= 0)
        memcpy(emulator->region_data + frame,
               ems->mem + (size_t)global_page * XXEMUL_EMS_PAGE_SIZE, XXEMUL_EMS_PAGE_SIZE);
    ems->phys_page[slot] = global_page;
}

static uint16_t xxemul_ems_free_pages(const xxemul_dos_ems *ems)
{
    uint16_t free = 0u, i;
    for (i = 0u; i < XXEMUL_EMS_TOTAL_PAGES; ++i) if (!ems->page_owner[i]) ++free;
    return free;
}

static xxemul_status xxemul_bios_ems(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    xxemul_dos_ems *ems = emulator->dos_ems;
    unsigned i;
    if (!ems) {
        ems = (xxemul_dos_ems *)calloc(1u, sizeof(*ems));
        if (!ems) { xxemul_bios_set_ax(emulator, 0x8800u); return XXEMUL_STATUS_OK; } /* software error */
        ems->mem = (uint8_t *)calloc(XXEMUL_EMS_TOTAL_PAGES, XXEMUL_EMS_PAGE_SIZE);
        if (!ems->mem) { free(ems); xxemul_bios_set_ax(emulator, 0x8800u); return XXEMUL_STATUS_OK; }
        ems->frame_seg = 0xe000u;
        for (i = 0u; i < 4u; ++i) { ems->phys_page[i] = -1; ems->saved_phys[i] = -1; }
        emulator->dos_ems = ems;
    }
    switch (function) {
        case 0x40u: xxemul_bios_set_ah(emulator, 0u); return XXEMUL_STATUS_OK; /* status OK */
        case 0x41u: /* page frame segment */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, ems->frame_seg);
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        case 0x42u: /* unallocated + total pages */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, xxemul_ems_free_pages(ems));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)XXEMUL_EMS_TOTAL_PAGES);
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        case 0x43u: { /* allocate BX pages, contiguous first-fit; return handle in DX */
            uint16_t want = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            unsigned h, run, start = 0u;
            if (want == 0u) { xxemul_bios_set_ah(emulator, 0x89u); return XXEMUL_STATUS_OK; } /* zero pages */
            for (h = 1u; h < XXEMUL_EMS_HANDLES; ++h) if (!ems->handle[h].used) break;
            if (h >= XXEMUL_EMS_HANDLES) { xxemul_bios_set_ah(emulator, 0x85u); return XXEMUL_STATUS_OK; } /* no handles */
            run = 0u;
            for (i = 0u; i < XXEMUL_EMS_TOTAL_PAGES; ++i) {
                if (ems->page_owner[i]) { run = 0u; continue; }
                if (run == 0u) start = i;
                if (++run == want) break;
            }
            if (run < want) { xxemul_bios_set_ah(emulator, 0x88u); return XXEMUL_STATUS_OK; } /* not enough pages */
            for (i = 0u; i < want; ++i) ems->page_owner[start + i] = (uint8_t)h;
            ems->handle[h].used = 1u; ems->handle[h].base = (uint16_t)start; ems->handle[h].count = want;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)h);
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0x44u: { /* map logical page BX of handle DX into physical slot AL */
            uint8_t slot = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            uint16_t logical = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (slot >= 4u) { xxemul_bios_set_ah(emulator, 0x8bu); return XXEMUL_STATUS_OK; } /* bad slot */
            if (h == 0u || h >= XXEMUL_EMS_HANDLES || !ems->handle[h].used) { xxemul_bios_set_ah(emulator, 0x83u); return XXEMUL_STATUS_OK; }
            if (logical == 0xffffu) { xxemul_ems_window(emulator, slot, -1); xxemul_bios_set_ah(emulator, 0u); return XXEMUL_STATUS_OK; } /* unmap */
            if (logical >= ems->handle[h].count) { xxemul_bios_set_ah(emulator, 0x8au); return XXEMUL_STATUS_OK; } /* bad logical page */
            xxemul_ems_window(emulator, slot, (int32_t)(ems->handle[h].base + logical));
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0x45u: { /* free handle DX */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (h == 0u || h >= XXEMUL_EMS_HANDLES || !ems->handle[h].used) { xxemul_bios_set_ah(emulator, 0x83u); return XXEMUL_STATUS_OK; }
            for (i = 0u; i < 4u; ++i) if (ems->phys_page[i] >= ems->handle[h].base && ems->phys_page[i] < ems->handle[h].base + ems->handle[h].count) ems->phys_page[i] = -1;
            for (i = 0u; i < ems->handle[h].count; ++i) ems->page_owner[ems->handle[h].base + i] = 0u;
            ems->handle[h].used = 0u; ems->handle[h].count = 0u;
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0x46u: /* EMM version 4.0 */
            xxemul_bios_set_ax(emulator, 0x0040u);
            return XXEMUL_STATUS_OK;
        case 0x47u: for (i = 0u; i < 4u; ++i) ems->saved_phys[i] = ems->phys_page[i]; xxemul_bios_set_ah(emulator, 0u); return XXEMUL_STATUS_OK;
        case 0x48u: for (i = 0u; i < 4u; ++i) if (ems->saved_phys[i] != ems->phys_page[i]) xxemul_ems_window(emulator, i, ems->saved_phys[i]); xxemul_bios_set_ah(emulator, 0u); return XXEMUL_STATUS_OK;
        case 0x4bu: { /* number of open handles */
            uint16_t count = 0u;
            for (i = 1u; i < XXEMUL_EMS_HANDLES; ++i) if (ems->handle[i].used) ++count;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, count);
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0x4cu: { /* pages owned by handle DX */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (h == 0u || h >= XXEMUL_EMS_HANDLES || !ems->handle[h].used) { xxemul_bios_set_ah(emulator, 0x83u); return XXEMUL_STATUS_OK; }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, ems->handle[h].count);
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0x51u: { /* reallocate handle DX to BX pages (only shrink or same, for the model) */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            uint16_t want = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            if (h == 0u || h >= XXEMUL_EMS_HANDLES || !ems->handle[h].used) { xxemul_bios_set_ah(emulator, 0x83u); return XXEMUL_STATUS_OK; }
            if (want <= ems->handle[h].count) {
                for (i = want; i < ems->handle[h].count; ++i) ems->page_owner[ems->handle[h].base + i] = 0u;
                ems->handle[h].count = want;
            } else {
                /* Grow only if the pages immediately after the run are free. */
                uint16_t extra = (uint16_t)(want - ems->handle[h].count), base = ems->handle[h].base;
                for (i = 0u; i < extra; ++i) if (base + ems->handle[h].count + i >= XXEMUL_EMS_TOTAL_PAGES || ems->page_owner[base + ems->handle[h].count + i]) { xxemul_bios_set_ah(emulator, 0x88u); return XXEMUL_STATUS_OK; }
                for (i = 0u; i < extra; ++i) ems->page_owner[base + ems->handle[h].count + i] = (uint8_t)h;
                ems->handle[h].count = want;
            }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, ems->handle[h].count);
            xxemul_bios_set_ah(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0xdeu: /* VCPI: not provided. A success here makes PMODE/W and other extenders take the VCPI path. */
            xxemul_bios_set_ah(emulator, 0x84u);
            return XXEMUL_STATUS_OK;
        default:
            xxemul_bios_set_ah(emulator, 0u); /* Report success for unmodelled EMS calls. */
            return XXEMUL_STATUS_OK;
    }
}

/* ---- XMS 3.0 (HIMEM) extended memory ------------------------------------- */

static uint32_t xxemul_xms_free_kb(const xxemul_dos_xms *xms)
{
    uint32_t used = 0u, i;
    for (i = 0u; i < XXEMUL_XMS_HANDLES; ++i) if (xms->handle[i].used) used += xms->handle[i].size_kb;
    return (used >= 0x10000u) ? 0u : (0x10000u - used); /* model a 64 MiB pool */
}

static xxemul_status xxemul_bios_xms(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    xxemul_dos_xms *xms = emulator->dos_xms;
    unsigned i;
    if (!xms) {
        xms = (xxemul_dos_xms *)calloc(1u, sizeof(*xms));
        if (!xms) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0x80u); return XXEMUL_STATUS_OK; }
        xms->a20 = 0u;
        emulator->dos_xms = xms;
    }
    switch (function) {
        case 0x00u: /* get version: AX=3.0 BCD, BX=driver rev, DX=1 (HMA present) */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0x0300u);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0x0300u);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 1u);
            return XXEMUL_STATUS_OK;
        case 0x01u: /* request HMA */
            if (xms->hma_allocated) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0x91u); return XXEMUL_STATUS_OK; }
            xms->hma_allocated = 1u; xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u); return XXEMUL_STATUS_OK;
        case 0x02u: /* release HMA */
            xms->hma_allocated = 0u; xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u); return XXEMUL_STATUS_OK;
        case 0x03u: case 0x05u: xms->a20 = 1u; xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u); return XXEMUL_STATUS_OK; /* enable A20 */
        case 0x04u: case 0x06u: xms->a20 = 0u; xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u); return XXEMUL_STATUS_OK; /* disable A20 */
        case 0x07u: xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, xms->a20 ? 1u : 0u); xxemul_bios_set_bl(emulator, 0u); return XXEMUL_STATUS_OK; /* query A20 */
        case 0x08u: { /* query free extended memory: AX=largest KB, DX=total KB */
            uint32_t freek = xxemul_xms_free_kb(xms);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, (uint16_t)(freek > 0xffffu ? 0xffffu : freek));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)(freek > 0xffffu ? 0xffffu : freek));
            xxemul_bios_set_bl(emulator, 0u);
            return XXEMUL_STATUS_OK;
        }
        case 0x09u: { /* allocate EMB of DX KB */
            uint32_t kb = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            unsigned h;
            if (kb == 0u) kb = 1u;
            if (kb > xxemul_xms_free_kb(xms)) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa0u); return XXEMUL_STATUS_OK; }
            for (h = 1u; h < XXEMUL_XMS_HANDLES; ++h) if (!xms->handle[h].used) break;
            if (h >= XXEMUL_XMS_HANDLES) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa1u); return XXEMUL_STATUS_OK; }
            xms->handle[h].mem = (uint8_t *)calloc(kb, 1024u);
            if (!xms->handle[h].mem) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa0u); return XXEMUL_STATUS_OK; }
            xms->handle[h].used = 1u; xms->handle[h].size_kb = kb; xms->handle[h].lock = 0u;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)h);
            return XXEMUL_STATUS_OK;
        }
        case 0x0au: { /* free EMB DX */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (h == 0u || h >= XXEMUL_XMS_HANDLES || !xms->handle[h].used) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa2u); return XXEMUL_STATUS_OK; }
            free(xms->handle[h].mem); xms->handle[h].mem = NULL; xms->handle[h].used = 0u; xms->handle[h].size_kb = 0u; xms->handle[h].lock = 0u;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u);
            return XXEMUL_STATUS_OK;
        }
        case 0x0bu: { /* move EMB: DS:SI -> 16-byte move descriptor */
            uint64_t desc = xxemul_dos_physical(emulator, emulator->x86.segment[XXEMUL_X86_DS], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI]);
            uint8_t *d; uint32_t len; uint16_t sh, dh; uint32_t so, dpo;
            uint8_t *src, *dst; uint64_t srcl, dstl;
            if (desc + 16u > emulator->region_size) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa7u); return XXEMUL_STATUS_OK; }
            d = &emulator->region_data[desc];
            len = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
            sh = (uint16_t)(d[4] | (d[5] << 8));
            so = (uint32_t)d[6] | ((uint32_t)d[7] << 8) | ((uint32_t)d[8] << 16) | ((uint32_t)d[9] << 24);
            dh = (uint16_t)(d[10] | (d[11] << 8));
            dpo = (uint32_t)d[12] | ((uint32_t)d[13] << 8) | ((uint32_t)d[14] << 16) | ((uint32_t)d[15] << 24);
            if (len & 1u) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa7u); return XXEMUL_STATUS_OK; } /* length must be even */
            if (sh == 0u) { srcl = (uint64_t)((so >> 16) & 0xffffu) * 16u + (so & 0xffffu); if (srcl + len > emulator->region_size) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa7u); return XXEMUL_STATUS_OK; } src = &emulator->region_data[srcl]; }
            else { if (sh >= XXEMUL_XMS_HANDLES || !xms->handle[sh].used || so + len > xms->handle[sh].size_kb * 1024u) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa3u); return XXEMUL_STATUS_OK; } src = xms->handle[sh].mem + so; }
            if (dh == 0u) { dstl = (uint64_t)((dpo >> 16) & 0xffffu) * 16u + (dpo & 0xffffu); if (dstl + len > emulator->region_size) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa7u); return XXEMUL_STATUS_OK; } dst = &emulator->region_data[dstl]; }
            else { if (dh >= XXEMUL_XMS_HANDLES || !xms->handle[dh].used || dpo + len > xms->handle[dh].size_kb * 1024u) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa5u); return XXEMUL_STATUS_OK; } dst = xms->handle[dh].mem + dpo; }
            memmove(dst, src, len);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u);
            return XXEMUL_STATUS_OK;
        }
        case 0x0cu: { /* lock EMB DX -> DX:BX = 32-bit linear (synthetic) */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            uint32_t lin;
            if (h == 0u || h >= XXEMUL_XMS_HANDLES || !xms->handle[h].used) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa2u); return XXEMUL_STATUS_OK; }
            xms->handle[h].lock++;
            lin = 0x100000u + (uint32_t)h * 0x100000u; /* synthetic >1 MiB address, unique per handle */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, (uint16_t)lin);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)(lin >> 16));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u);
            return XXEMUL_STATUS_OK;
        }
        case 0x0du: { /* unlock EMB DX */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (h == 0u || h >= XXEMUL_XMS_HANDLES || !xms->handle[h].used) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa2u); return XXEMUL_STATUS_OK; }
            if (xms->handle[h].lock) xms->handle[h].lock--;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u);
            return XXEMUL_STATUS_OK;
        }
        case 0x0eu: { /* get EMB handle information */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            uint16_t frees = 0u;
            if (h == 0u || h >= XXEMUL_XMS_HANDLES || !xms->handle[h].used) { xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u); xxemul_bios_set_bl(emulator, 0xa2u); return XXEMUL_STATUS_OK; }
            for (i = 1u; i < XXEMUL_XMS_HANDLES; ++i) if (!xms->handle[i].used) ++frees;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, (uint16_t)((xms->handle[h].lock << 8) | (frees & 0xffu)));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)xms->handle[h].size_kb);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 1u);
            return XXEMUL_STATUS_OK;
        }
        case 0x0fu: { /* reallocate EMB DX to BX KB */
            uint16_t h = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            uint32_t kb = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX], old;
            uint8_t *mem, error = 0u;
            if (kb == 0u) kb = 1u;
            if (h == 0u || h >= XXEMUL_XMS_HANDLES || !xms->handle[h].used) error = 0xa2u;
            else if (xms->handle[h].lock) error = 0xabu;
            else if (kb > xms->handle[h].size_kb + xxemul_xms_free_kb(xms)) error = 0xa0u;
            else if ((mem = (uint8_t *)realloc(xms->handle[h].mem, (size_t)kb * 1024u)) == NULL) error = 0xa0u;
            else {
                old = xms->handle[h].size_kb;
                if (kb > old) memset(mem + (size_t)old * 1024u, 0, (size_t)(kb - old) * 1024u);
                xms->handle[h].mem = mem;
                xms->handle[h].size_kb = kb;
            }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, error ? 0u : 1u);
            if (error) xxemul_bios_set_bl(emulator, error);
            return XXEMUL_STATUS_OK;
        }
        case 0x10u: case 0x11u: /* request / release UMB: no UMBs modelled */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u);
            xxemul_bios_set_bl(emulator, 0xb1u); /* no UMBs available */
            return XXEMUL_STATUS_OK;
        default:
            /* Let callers fall back to supported XMS functions. */
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, 0u);
            xxemul_bios_set_bl(emulator, 0x80u);
            return XXEMUL_STATUS_OK;
    }
}

static xxemul_status xxemul_bios_multiplex(xxemul *emulator)
{
    uint16_t function = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];

    if (function == 0x1687u) {
        /* One DPMI client at a time: a child may become the client (Borland's RTM.EXE, started by a
         * stub) only while its parents run in real mode. */
        if ((emulator->dos_dpmi_next_selector != 0u && emulator->dos_dpmi_owner_depth != xxemul_dos_files_depth(emulator)) || !xxemul_dpmi_prepare(emulator)) {
            xxemul_bios_set_ax(emulator, 1u);
            return XXEMUL_STATUS_OK;
        }
        xxemul_bios_set_ax(emulator, 0u);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 1u);
        /* DPMI 0.9, 386 CPU, no caller-allocated private paragraphs. */
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 3u);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 0x005au);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RSI, 0u);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDI, 0x0200u);
        emulator->x86.segment[XXEMUL_X86_ES] = 0xf000u;
        return XXEMUL_STATUS_OK;
    }
    if (function == 0x4300u) {
        /* XMS installation check: AL=0x80 means the driver is present. */
        xxemul_bios_set_ax(emulator, 0x4380u);
        return XXEMUL_STATUS_OK;
    }
    if (function == 0x4310u) {
        /* Return the far pointer to the XMS driver control function in ES:BX. */
        emulator->x86.segment[XXEMUL_X86_ES] = XXEMUL_DOS_ROM_SEGMENT;
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, XXEMUL_DOS_XMS_ENTRY_OFFSET);
        return XXEMUL_STATUS_OK;
    }
    if ((function >> 8u) == 0x15u) {
        /* MSCDEX CD-ROM extensions. Reports the manager present with
         * dos_cdrom_drives drives (0 when no ISO is mounted); ISO-9660 file
         * access needs a mounted image and is not modelled here. */
        uint8_t sub = (uint8_t)function;
        switch (sub) {
            case 0x00u: /* installation check: BX = CD drives, CX = first drive letter */
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, emulator->dos_cdrom_drives);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, emulator->dos_cdrom_drives ? emulator->dos_cdrom_first : 0u);
                return XXEMUL_STATUS_OK;
            case 0x0bu: { /* drive check: CX = drive letter; AX != 0 if it is a CD */
                uint16_t cx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                int is_cd = emulator->dos_cdrom_drives && cx >= emulator->dos_cdrom_first && cx < (unsigned)(emulator->dos_cdrom_first + emulator->dos_cdrom_drives);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, (uint16_t)(is_cd ? 1u : 0u));
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0xadadu); /* MSCDEX present signature */
                return XXEMUL_STATUS_OK;
            }
            case 0x0cu: /* get MSCDEX version: BH = major, BL = minor */
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0x021eu); /* 2.30 */
                return XXEMUL_STATUS_OK;
            case 0x0du: { /* get CD-ROM drive letters: ES:BX buffer, one byte per drive */
                uint64_t at = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX]);
                unsigned k;
                for (k = 0u; k < emulator->dos_cdrom_drives && at + k < emulator->region_size; ++k)
                    emulator->region_data[at + k] = (uint8_t)(emulator->dos_cdrom_first + k);
                return XXEMUL_STATUS_OK;
            }
            default:
                return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_bios_dpmi(xxemul *emulator)
{
    /* DPMI errors must be explicit; reporting success would corrupt clients. */
    xxemul_bios_set_ax(emulator, 0x8001u);
    emulator->x86.flags |= UINT64_C(1);
    return XXEMUL_STATUS_OK;
}

static uint16_t xxemul_bios_extended_memory(const xxemul *emulator)
{
    uint64_t end = emulator->region_size;

    /* A running DPMI client and its host already own extended memory. */
    if (emulator->dos_dpmi_next_selector || emulator->region_address != 0u) return 0u;
    if (emulator->dos_dpmi_heap_limit && end > emulator->dos_dpmi_heap_limit) end = emulator->dos_dpmi_heap_limit;
    return xxemul_bios_extended_memory_kib(end);
}

static xxemul_status xxemul_bios_interrupt_inner(xxemul *emulator, uint8_t vector);

static xxemul_status xxemul_bios_disk(xxemul *emulator)
{
    /* INT 13h fixed-disk BIOS: enough to let a program detect a hard disk from
     * the machine profile. Drives 80h+ are fixed disks; floppies are reported
     * as a successful no-op (the diskette controller is not modeled here).
     * Real sector I/O has no backing image, so it returns a media error. */
    const xxemul_machine_profile *profile = &emulator->machine_profile;
    uint8_t function = xxemul_bios_ah(emulator);
    uint8_t drive = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    const uint16_t cylinders = 1024u, heads = 16u, sectors_per_track = 63u;
    uint32_t total_sectors = (uint32_t)profile->fixed_disk_mib * 2048u; /* MiB * 1024*1024/512 */

    if (drive < 0x80u) {
        emulator->x86.gpr[XXEMUL_X86_RAX] &= ~UINT64_C(0xff00);
        emulator->x86.flags &= ~UINT64_C(1);
        return XXEMUL_STATUS_OK;
    }
    if ((uint8_t)(drive - 0x80u) >= profile->fixed_disk_count) {
        /* No such fixed disk: carry set, AH=01h invalid drive. */
        emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | 0x0100u;
        emulator->x86.flags |= UINT64_C(1);
        return XXEMUL_STATUS_OK;
    }
    switch (function) {
        case 0x00u: /* reset */
        case 0x01u: /* status of last operation */
        case 0x09u: /* initialize drive parameters */
        case 0x0cu: /* seek */
        case 0x0du: /* reset fixed disk */
        case 0x10u: /* test drive ready */
        case 0x11u: /* recalibrate */
            emulator->x86.gpr[XXEMUL_X86_RAX] &= ~UINT64_C(0xff00);
            emulator->x86.flags &= ~UINT64_C(1);
            return XXEMUL_STATUS_OK;
        case 0x08u: { /* get drive parameters */
            uint16_t max_cyl = (uint16_t)(cylinders - 1u);
            emulator->x86.gpr[XXEMUL_X86_RAX] &= ~UINT64_C(0xff00);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX,
                (uint16_t)(((max_cyl & 0xffu) << 8) | ((max_cyl >> 2) & 0xc0u) | (sectors_per_track & 0x3fu)));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX,
                (uint16_t)(((uint16_t)(heads - 1u) << 8) | profile->fixed_disk_count));
            emulator->x86.gpr[XXEMUL_X86_RBX] &= ~UINT64_C(0xff); /* BL drive type: unspecified */
            emulator->x86.flags &= ~UINT64_C(1);
            return XXEMUL_STATUS_OK;
        }
        case 0x15u: /* get disk type: AH=03h fixed disk, CX:DX total sectors */
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | 0x0300u;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, (uint16_t)(total_sectors >> 16));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)(total_sectors & 0xffffu));
            emulator->x86.flags &= ~UINT64_C(1);
            return XXEMUL_STATUS_OK;
        default:
            /* Read/write/verify have no backing image: AH=04h sector not found. */
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | 0x0400u;
            emulator->x86.flags |= UINT64_C(1);
            return XXEMUL_STATUS_OK;
    }
}

xxemul_status xxemul_bios_interrupt(xxemul *emulator, uint8_t vector)
{
    uint16_t saved[6];
    xxemul_status status;
    memcpy(saved, emulator->x86.segment, sizeof(saved));
    status = xxemul_bios_interrupt_inner(emulator, vector);
    xxemul_dos_refresh_segments(emulator, saved);
    return status;
}

static void xxemul_bios_set_ah(xxemul *emulator, uint8_t value)
{
    emulator->x86.gpr[XXEMUL_X86_RAX] =
        (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | ((uint64_t)value << 8u);
}

/* INT 17h: parallel printer. DX selects the printer, AH the function. */
static xxemul_status xxemul_bios_printer(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    uint16_t printer = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    if (printer >= emulator->parallel_ports) {
        xxemul_bios_set_ah(emulator, 0x01u); /* Timeout: no such printer. */
        return XXEMUL_STATUS_OK;
    }
    if (function == 0u) {
        uint8_t byte = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
        xxemul_dos_printer_byte(emulator, byte);
    }
    /* Selected, not busy, acknowledge: ready for the next byte. */
    xxemul_bios_set_ah(emulator, 0x90u);
    return XXEMUL_STATUS_OK;
}

/* INT 14h: serial port. DX selects the port, AH the function. */
static xxemul_status xxemul_bios_serial(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    uint16_t port = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    if (port >= emulator->serial_ports) {
        xxemul_bios_set_ax(emulator, 0x8000u); /* Line-status timeout: no such port. */
        return XXEMUL_STATUS_OK;
    }
    switch (function) {
        case 1u: /* Transmit AL. */
            if (emulator->echo_serial) {
                uint8_t byte = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                xxemul_emit_output(emulator, 1, &byte, 1u);
            }
            xxemul_bios_set_ah(emulator, 0x60u); /* Holding + shift register empty. */
            return XXEMUL_STATUS_OK;
        case 2u: { /* Receive a byte from the port's FIFO, else time out. */
            uint8_t byte = 0u;
            if (xxemul_dos_serial_pop(emulator, port, &byte))
                xxemul_bios_set_ax(emulator, (uint16_t)(0x6000u | byte)); /* AH ready, AL = byte. */
            else
                xxemul_bios_set_ax(emulator, 0x8000u); /* Timeout, no data. */
            return XXEMUL_STATUS_OK;
        }
        case 0u: { /* Initialise: AL = baud(7-5)/parity(4-3)/stop(2)/wordlen(1-0). */
            static const uint16_t baud_divisor[8] = {1047u, 768u, 384u, 192u, 96u, 48u, 24u, 12u};
            uint8_t params = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            xxemul_dos_uart *uart = &emulator->uart[port];
            uint16_t divisor = baud_divisor[(params >> 5u) & 0x07u];
            uint8_t lcr = (uint8_t)(params & 0x03u);            /* word length 5-8 bits */
            if (params & 0x04u) lcr |= 0x04u;                   /* 2 stop bits */
            if (params & 0x08u) lcr |= ((params & 0x10u) ? 0x18u : 0x08u); /* even : odd parity */
            uart->dll = (uint8_t)divisor;
            uart->dlm = (uint8_t)(divisor >> 8u);
            uart->lcr = lcr;
        } /* fall through to report status */
        /* FALLTHROUGH */
        case 3u: /* Status. */
        default: {
            /* AH = line status: THR+TSR empty, DR when data waiting, latched errors.
             * AL = modem status: fed lines (MSR) or the DSR+CTS default. */
            unsigned msr = emulator->uart[port].msr_valid ? emulator->uart[port].msr : 0x30u;
            uint8_t lsr = (uint8_t)(0x60u | (xxemul_serial_rx_count(emulator, port) ? 0x01u : 0u)
                                         | (emulator->uart[port].lsr_errors & 0x1Eu));
            xxemul_bios_set_ax(emulator, (uint16_t)(((unsigned)lsr << 8u) | (msr & 0xFFu)));
            return XXEMUL_STATUS_OK;
        }
    }
}

static xxemul_status xxemul_bios_interrupt_inner(xxemul *emulator, uint8_t vector)
{
    switch (vector) {
        case 0x10u: return xxemul_bios_video(emulator);
        case 0x11u: xxemul_bios_set_ax(emulator, xxemul_equipment_word(emulator)); return XXEMUL_STATUS_OK;
        case 0x14u: return xxemul_bios_serial(emulator);
        case 0x17u: return xxemul_bios_printer(emulator);
        case 0x12u: xxemul_bios_set_ax(emulator, emulator->machine_profile.conventional_kib); return XXEMUL_STATUS_OK;
        case 0x16u: return xxemul_bios_keyboard(emulator);
        case 0x15u:
            if (xxemul_bios_ah(emulator) == 0x88u) {
                xxemul_bios_set_ax(emulator, xxemul_bios_extended_memory(emulator));
                emulator->x86.flags &= ~UINT64_C(1);
                return XXEMUL_STATUS_OK;
            }
            if (xxemul_bios_ah(emulator) == 0x84u) {
                /* Game port. DX=0000 reads the buttons, DX=0001 the resistive
                 * axes. The buttons appear in AL bits 7-4, 0 while pressed. */
                uint16_t subfunction = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
                if (!emulator->dos_joystick.enabled) {
                    emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | 0x8600u;
                    emulator->x86.flags |= UINT64_C(1);
                    return XXEMUL_STATUS_OK;
                }
                if (subfunction == 0u) {
                    emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) |
                        (uint8_t)((~emulator->dos_joystick.buttons & 0x0fu) << 4u);
                    emulator->x86.flags &= ~UINT64_C(1);
                    return XXEMUL_STATUS_OK;
                }
                if (subfunction == 1u) {
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, emulator->dos_joystick.axis[0]);
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, emulator->dos_joystick.axis[1]);
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, emulator->dos_joystick.axis[2]);
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, emulator->dos_joystick.axis[3]);
                    emulator->x86.flags &= ~UINT64_C(1);
                    return XXEMUL_STATUS_OK;
                }
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | 0x8600u;
                emulator->x86.flags |= UINT64_C(1);
                return XXEMUL_STATUS_OK;
            }
            xxemul_bios_set_ax(emulator, 0x8600u);
            emulator->x86.flags |= UINT64_C(1);
            return XXEMUL_STATUS_OK;
        case 0x1au:
            if (xxemul_bios_ah(emulator) == 0u) {
                xxemul_dos_bios_read_clock(emulator);
                return XXEMUL_STATUS_OK;
            }
            if (xxemul_bios_ah(emulator) == 1u) {
                uint32_t ticks = ((uint32_t)(uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX] << 16u) | (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
                bios_store_ticks(emulator, ticks % 0x1800b0u);
                emulator->region_data[0x470u] = 0;
                if (emulator->dos_pit0.reload == XXEMUL_BIOS_PIT_RELOAD && !emulator->dos_pit0.next_reload &&
                    emulator->dos_pit0.mode == 3u && emulator->dos_pit0.clocks_left) {
                    emulator->dos_pit0.output_high = 1u;
                    emulator->dos_pit0.clocks_left = XXEMUL_BIOS_PIT_RELOAD / 2u;
                }
                emulator->x86.flags &= ~UINT64_C(1);
                return XXEMUL_STATUS_OK;
            }
            if (xxemul_bios_ah(emulator) == 2u || xxemul_bios_ah(emulator) == 4u) {
                /* Real-time clock read from the guest wall clock, packed BCD. */
                time_t raw = (time_t)xxemul_guest_unixtime(emulator);
                struct tm now;
#if defined(_WIN32)
                int ok = raw != (time_t)-1 && localtime_s(&now, &raw) == 0;
#else
                int ok = raw != (time_t)-1 && localtime_r(&raw, &now) != NULL;
#endif
                if (!ok) { emulator->x86.flags |= UINT64_C(1); return XXEMUL_STATUS_OK; }
                int year = now.tm_year + 1900;
                uint8_t ch, cl, dh, dl;
                if (xxemul_bios_ah(emulator) == 2u) {
                    ch = XXEMUL_BCD(now.tm_hour); cl = XXEMUL_BCD(now.tm_min);
                    dh = XXEMUL_BCD(now.tm_sec); dl = 0u; /* no daylight-saving advance */
                } else {
                    ch = XXEMUL_BCD(year / 100); cl = XXEMUL_BCD(year % 100);
                    dh = XXEMUL_BCD(now.tm_mon + 1); dl = XXEMUL_BCD(now.tm_mday);
                }
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, ((uint16_t)ch << 8u) | cl);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, ((uint16_t)dh << 8u) | dl);
                emulator->x86.flags &= ~UINT64_C(1);
                return XXEMUL_STATUS_OK;
            }
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        case 0x2fu: return xxemul_bios_multiplex(emulator);
        case 0x31u: return xxemul_bios_dpmi(emulator);
        case 0x67u: return xxemul_bios_ems(emulator);
        case XXEMUL_DOS_XMS_VECTOR: return xxemul_bios_xms(emulator);
        case 0x13u: return xxemul_bios_disk(emulator);
        case 0x33u: return xxemul_dos_mouse_interrupt(emulator);
        case 0x04u:
            /* INT 4: overflow (triggered by INTO). Treat as NOP. */
            return XXEMUL_STATUS_OK;
        default:
            /* Unknown BIOS interrupt vector: silently ignore in DOS real mode. */
            return XXEMUL_STATUS_OK;
    }
}
