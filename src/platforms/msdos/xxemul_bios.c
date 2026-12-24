/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul_internal.h"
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

void xxemul_bios_initialize_vectors(xxemul *emulator)
{
    /* DOS extenders read the model byte to choose an A20 control method.
     * Identify the emulated 8042 and cascaded PICs as PC/AT compatible.
     * The synthetic ROM has no boot code, so its reset entry halts. */
    static const uint8_t reset_vector[] = {
        0xeau, (uint8_t)(XXEMUL_BIOS_RESET_STUB_OFFSET & 0xffu), (uint8_t)(XXEMUL_BIOS_RESET_STUB_OFFSET >> 8u),
        (uint8_t)(XXEMUL_DOS_ROM_SEGMENT & 0xffu), (uint8_t)(XXEMUL_DOS_ROM_SEGMENT >> 8u), '1', '1', '/', '1', '5', '/', '8', '5', 0x00u, 0xfcu, 0x55u};
    uint8_t *memory = emulator->region_data;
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
    /* Match the ROM default for the unused software vectors above EMS. */
    for (unsigned vector = 0x68u; vector <= 0x6fu; ++vector) {
        bios_iret_vector(memory, vector, 0x1060u);
    }
    memory[(XXEMUL_DOS_ROM_SEGMENT << 4u) + XXEMUL_BIOS_RESET_STUB_OFFSET] = 0xf4u;
    memcpy(memory + XXEMUL_BIOS_RESET_VECTOR_ADDRESS, reset_vector, sizeof(reset_vector));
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

static uint32_t bios_ticks(const xxemul *emulator)
{
    const uint8_t *p = emulator->region_data + 0x46cu;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

static void bios_store_ticks(xxemul *emulator, uint32_t ticks)
{
    uint8_t *p = emulator->region_data + 0x46cu;
    unsigned i;
    for (i = 0; i < 4u; ++i) p[i] = (uint8_t)(ticks >> (i * 8u));
}

void xxemul_bios_service_timer(xxemul *emulator)
{
    uint32_t ticks = bios_ticks(emulator) + 1u;
    /* Bounded DPMI default-BIOS host service. The dispatcher has checked
     * ownership/IF/PIC/shadow/in-service and consumes this pending period;
     * this does not manufacture a protected interrupt frame or a second IRQ. */
    if (ticks >= 0x1800b0u) {
        ticks = 0;
        emulator->region_data[0x470u] = 1u;
    }
    bios_store_ticks(emulator, ticks);
}

void xxemul_bios_advance_clock(xxemul *emulator)
{
    if (!emulator->dos_mode || emulator->region_address != 0u || emulator->region_size <= 0x470u) return;
    xxemul_pit0 *timer = &emulator->dos_pit0;
    if (!timer->clocks_left) return; /* Awaiting the complete initial count. */
    uint32_t clocks = xxemul_dos_clock_quantum(emulator);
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

static xxemul_status xxemul_bios_video(xxemul *emulator)
{
    uint8_t function = xxemul_bios_ah(emulator);
    xxemul_status status;
    uint16_t count;
    uint16_t index;
    uint16_t x;
    uint16_t y;
    size_t cell;
    uint8_t character;

    switch (function) {
        case 0x00u:
            status = xxemul_video_set_mode(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]);
            if (status != XXEMUL_STATUS_OK) return status;
            emulator->region_data[0x449u] = emulator->video_mode;
            emulator->region_data[0x44au] = (uint8_t)xxemul_video_text_columns(emulator->video_mode);
            emulator->region_data[0x44bu] = 0u;
            emulator->region_data[0x463u] = emulator->video_mode == 7u ? 0xb4u : 0xd4u;
            emulator->region_data[0x464u] = 3u;
            return XXEMUL_STATUS_OK;
        case 0x02u:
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
            emulator->region_data[0x462u] = (uint8_t)page; /* BDA active page */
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
        case 0x0eu: xxemul_video_putc(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]); return XXEMUL_STATUS_OK;
        case 0x10u: {
            /* Palette / DAC register functions. Our renderer reads colors
             * straight from the 256-entry DAC (see palette_color()), so the DAC
             * subfunctions are what matter for color fidelity: a game that loads
             * its palette this way (e.g. AX=1012h) otherwise draws correct
             * pixels through a stale default palette. 6-bit components are
             * expanded to 8 bits exactly as the 3C9h DAC port write does. */
            uint8_t sub = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            xxemul_vga_dac *dac = xxemul_vga_dac_state(emulator);
            if (sub == 0x10u) {
                unsigned idx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffu;
                uint8_t r = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RDX] >> 8);
                uint8_t g = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RCX] >> 8);
                uint8_t b = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                dac->colors[idx] = xxemul_dac_rgb6(r, g, b);
            } else if (sub == 0x12u) {
                unsigned start = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffu;
                unsigned n = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
                uint64_t base = xxemul_dos_physical(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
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
                uint64_t base = xxemul_dos_physical(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
                for (unsigned i = 0; i < n && start + i < 256u; ++i) {
                    uint64_t at = base + (uint64_t)i * 3u;
                    if (at + 2u >= emulator->region_size) break;
                    uint32_t c = dac->colors[start + i];
                    emulator->region_data[at] = (uint8_t)((((c >> 16) & 0xffu) * 63u + 127u) / 255u);
                    emulator->region_data[at + 1u] = (uint8_t)((((c >> 8) & 0xffu) * 63u + 127u) / 255u);
                    emulator->region_data[at + 2u] = (uint8_t)(((c & 0xffu) * 63u + 127u) / 255u);
                }
            } else if (sub == 0x1au) {
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0x0000u); /* color mode, page 0 */
            }
            /* 00h/02h (attribute palette), 03h, 13h, 1Bh: accepted, not modeled. */
            return XXEMUL_STATUS_OK;
        }
        case 0x0fu:
            xxemul_bios_set_ax(emulator, (uint16_t)(xxemul_video_text_columns(emulator->video_mode) << 8) | emulator->video_mode);
            emulator->x86.gpr[XXEMUL_X86_RBX] &= ~UINT64_C(0xff00);
            return XXEMUL_STATUS_OK;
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
            uint64_t at = xxemul_dos_physical(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI]);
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
            /* AL is deliberately left unchanged (not set to 1Bh). Detectors that
             * scan the returned block for non-zero data still see a VGA (e.g.
             * Bananoid); but programs that gate a separate VGA-only render path on
             * AL==1Bh (e.g. Hugo) keep their EGA path, which this emulator renders
             * correctly, avoiding a regression on games that already worked. */
            return XXEMUL_STATUS_OK;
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
            if (emulator->key_count == 0u) {
                emulator->x86.flags |= UINT64_C(0x40);
            } else {
                emulator->x86.flags &= ~UINT64_C(0x40);
                xxemul_bios_set_ax(emulator, emulator->key_queue[emulator->key_head]);
            }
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
        /* XMS installation check: AL=0 means no XMS driver. */
        emulator->x86.gpr[XXEMUL_X86_RAX] &= ~UINT64_C(0xff);
        return XXEMUL_STATUS_OK;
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
    if (function == 0u && emulator->echo_parallel) {
        uint8_t byte = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
        xxemul_emit_output(emulator, 1, &byte, 1u);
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
        case 0u: /* Initialise. */
        case 3u: /* Status. */
        default:
            /* AH = line status (transmit ready), AL = modem status (DSR+CTS). */
            xxemul_bios_set_ax(emulator, 0x6030u);
            return XXEMUL_STATUS_OK;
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
                uint32_t ticks = bios_ticks(emulator);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, ticks >> 16u);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, ticks & 0xffffu);
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | emulator->region_data[0x470u];
                emulator->region_data[0x470u] = 0;
                emulator->x86.flags &= ~UINT64_C(1);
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
        case 0x67u: xxemul_bios_set_ax(emulator, 0x8f00u); return XXEMUL_STATUS_OK;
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
