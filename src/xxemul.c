/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul_internal.h"
#include "xxemul_x86_x87_env.h"
#include "platforms/windows/xxemul_windows.h"
#include "platforms/linux/xxemul_linux.h"
#include "platforms/amigaos/xxemul_amigaos.h"
#if XXEMUL_ENABLE_ATARIST
#include "platforms/atarist/xxemul_atarist.h"
#endif
#include "platforms/darwin/xxemul_darwin.h"
#include "platforms/msdos/xxemul_dos_files.h"
#include "platforms/os2/xxemul_os2.h"
#include "platforms/win16/xxemul_win16.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xxemul/xxemul_audio.h>
#include <xxemul/xxemul_file.h>
#if defined(_WIN32)
#include <windows.h>
#endif

#if XXEMUL_ENABLE_ELF
static void xxemul_linux_output_bridge(void *context, int descriptor, const void *bytes, size_t size)
{
    xxemul_emit_output((xxemul *)context, descriptor, bytes, size);
}
#endif

int xxemul_emit_output(xxemul *emulator, int stream, const void *bytes, size_t size)
{
    if (emulator == NULL || emulator->stream_output == NULL) return 0;
    emulator->stream_output(emulator->stream_output_context, stream, bytes, size);
    return 1;
}

/* Route one LPT byte to the capture file when set, otherwise to the stdout echo. */
void xxemul_dos_printer_byte(xxemul *emulator, uint8_t byte)
{
    if (emulator == NULL) return;
    if (emulator->dos_printer_file != NULL) {
        fputc((int)byte, (FILE *)emulator->dos_printer_file);
        fflush((FILE *)emulator->dos_printer_file);
        return;
    }
    if (emulator->echo_parallel) xxemul_emit_output(emulator, 1, &byte, 1u);
}

int xxemul_set_printer_file(xxemul *emulator, const char *path)
{
    if (emulator == NULL) return 1;
    if (emulator->dos_printer_file != NULL) { fclose((FILE *)emulator->dos_printer_file); emulator->dos_printer_file = NULL; }
    if (path == NULL) return 0;
    emulator->dos_printer_file = (void *)xxemul_fopen_utf8(path, "wb");
    return emulator->dos_printer_file != NULL ? 0 : 1;
}

static int xxemul_region_contains(const xxemul *emulator, uint64_t address, size_t size, size_t *offset)
{
    uint64_t relative;

    if (emulator == NULL || address < emulator->region_address) {
        return 0;
    }
    relative = address - emulator->region_address;
    if (relative > (uint64_t)emulator->region_size) {
        return 0;
    }
    if (size > emulator->region_size - (size_t)relative) {
        return 0;
    }
    if (offset != NULL) {
        *offset = (size_t)relative;
    }
    return 1;
}

static int xxemul_config_addressable(const xxemul_config *config, cdisasm_cpu_id cpu)
{
    uint64_t last_address;
#if !XXEMUL_ENABLE_Z80
    (void)cpu;
#endif

    if (config->region_size == 0 || (uint64_t)(config->region_size - 1) > UINT64_MAX - config->region_address) {
        return 0;
    }
    last_address = config->region_address + (uint64_t)(config->region_size - 1);
    switch (config->mode) {
        case XXEMUL_MODE_X86_16: case XXEMUL_MODE_MOS65XX_16: case XXEMUL_MODE_M680X_16:
            if (last_address > UINT16_MAX) return 0;
            break;
#if XXEMUL_ENABLE_Z80
        case XXEMUL_MODE_Z80_16:
            /* eZ80 MBASE selects the physical 64 KiB window in short mode. */
            if (last_address > (cpu == CDISASM_Z80_CPU_EZ80 || cpu == CDISASM_Z80_CPU_EZ80_ADL ? UINT32_C(0xffffff) : UINT16_MAX))
                return 0;
            break;
#endif
        case XXEMUL_MODE_MOS65XX_24: case XXEMUL_MODE_Z80_24:
            if (last_address > UINT32_C(0xffffff)) return 0;
            break;
        case XXEMUL_MODE_SPU_32:
            if (last_address > UINT32_C(0x3ffff)) return 0;
            break;
        case XXEMUL_MODE_X86_32: case XXEMUL_MODE_ARM_A32: case XXEMUL_MODE_ARM_T32: case XXEMUL_MODE_MIPS32:
        case XXEMUL_MODE_MIPS32_BE: case XXEMUL_MODE_M68K: case XXEMUL_MODE_PPC32_BE: case XXEMUL_MODE_PPC32_LE: case XXEMUL_MODE_PPC32_VLE: case XXEMUL_MODE_RISCV32:
        case XXEMUL_MODE_SPARC32:
            if (last_address > UINT32_MAX) return 0;
            break;
    }
    return config->entry_address >= config->region_address && config->entry_address <= last_address;
}

static xxemul *xxemul_allocate_cpu(xxemul_arch arch, xxemul_mode mode, cdisasm_cpu_id cpu, uint64_t region_address, size_t region_size, xxemul_status *status)
{
    xxemul *emulator;

#if XXEMUL_ENABLE_MIPS && !USE_EXTRA_OPCODES
    /* Both I7200 profiles execute exclusively from the optional nanoMIPS catalog. */
    if (cpu == CDISASM_MIPS_CPU_I7200 || cpu == CDISASM_MIPS_CPU_I7200_DSP) {
        if (status) *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return NULL;
    }
#endif
    if (!arch || !cpu || xxemul_cpu_arch(cpu) != arch) {
        if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
        return NULL;
    }
    emulator = (xxemul *)xx_mem_calloc(1, sizeof(*emulator));
    if (emulator == NULL) {
        if (status != NULL) {
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        return NULL;
    }
    emulator->region_data = (uint8_t *)xx_mem_calloc(1, region_size);
    if (emulator->region_data == NULL) {
        xx_mem_free(emulator);
        if (status != NULL) {
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        return NULL;
    }
    xxemul_machine_profile_default(&emulator->machine_profile);
    xxemul_windows_analysis_profile_default(&emulator->windows_analysis_profile);
    xxemul_volume_default(&emulator->volume);
    emulator->serial_ports = 2u; /* A typical PC/AT: COM1 + COM2. */
    emulator->parallel_ports = 1u;
    emulator->arch = arch;
    emulator->mode = mode;
    if (!xxemul_cpu_configure(emulator, cpu)) {
        xx_mem_free(emulator->region_data);
        xx_mem_free(emulator);
        if (status != NULL) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
        return NULL;
    }
    if (arch == XXEMUL_ARCH_X86) {
        emulator->dos_pic_master_offset = 8u;
        emulator->dos_pic_slave_offset = 0x70u;
        emulator->dos_pit_clocks_per_instruction = XXEMUL_DOS_AUDIO_CLOCKS_PER_INSTRUCTION;
    }
    emulator->region_address = region_address;
    emulator->region_size = region_size;
    emulator->video_mode = 3u;
    emulator->text_attribute = 7u;
    emulator->x87_control = 0x037fu;
    emulator->x87_tags = UINT16_C(0xffff);
    xxemul_x87_check_env_layout(emulator);
    emulator->x86_mxcsr = UINT32_C(0x1f80);
    emulator->x86_debug[4] = UINT32_C(0xffff0ff0);
    emulator->x86_debug[5] = UINT32_C(0x400);
    emulator->windows_fault_dispatch = 1;
    if (status != NULL) {
        *status = XXEMUL_STATUS_OK;
    }
    return emulator;
}

xxemul *xxemul_create_empty(xxemul_arch arch, xxemul_mode mode, uint64_t region_address, size_t region_size, xxemul_status *status)
{
#if XXEMUL_ENABLE_PPC
    if (arch == XXEMUL_ARCH_PPC && (mode == XXEMUL_MODE_PPC64_BE || mode == XXEMUL_MODE_PPC64_LE))
        return xxemul_allocate_cpu(arch, mode, CDISASM_PPC_CPU_PPC64, region_address, region_size, status);
#endif
    return xxemul_allocate_cpu(arch, mode, xxemul_default_cpu(arch), region_address, region_size, status);
}

xxemul_status xxemul_dos_set_clock_quantum(xxemul *emulator, unsigned pit_clocks_per_instruction)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step ||
        pit_clocks_per_instruction < XXEMUL_DOS_AUDIO_HIGH_RATE_CLOCKS_PER_INSTRUCTION ||
        pit_clocks_per_instruction > XXEMUL_DOS_AUDIO_CLOCKS_PER_INSTRUCTION)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->dos_pit_clocks_per_instruction = pit_clocks_per_instruction;
    return XXEMUL_STATUS_OK;
}

static uint32_t dos_speed_step(unsigned instructions_per_ms)
{
    const uint64_t step = (UINT64_C(1193182) << 20) / (UINT64_C(1000) * instructions_per_ms);
    return step > 16u * XXEMUL_DOS_CLOCK_ONE ? 16u * XXEMUL_DOS_CLOCK_ONE : (uint32_t)step;
}

xxemul_status xxemul_dos_set_speed(xxemul *emulator, unsigned instructions_per_ms, unsigned protected_mode_instructions_per_ms)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step || instructions_per_ms > 1000000u || protected_mode_instructions_per_ms > 1000000u ||
        !instructions_per_ms != !protected_mode_instructions_per_ms) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->dos_clock_step = instructions_per_ms ? dos_speed_step(instructions_per_ms) : 0u;
    emulator->dos_clock_step_protected = instructions_per_ms ? dos_speed_step(protected_mode_instructions_per_ms) : 0u;
    emulator->dos_clock_part = 0u;
    return XXEMUL_STATUS_OK;
}

uint64_t xxemul_dos_clock(const xxemul *emulator)
{
    return emulator && emulator->dos_mode ? emulator->dos_clock_total : 0u;
}

uint64_t xxemul_dos_instructions_in(const xxemul *emulator, uint64_t pit_clocks)
{
    return emulator && emulator->dos_mode && pit_clocks < (UINT64_C(1) << 40) ? (pit_clocks << 20) / xxemul_dos_clock_step(emulator) + 1u : 0u;
}

xxemul_status xxemul_dos_set_programmed_clock_limit(xxemul *emulator, unsigned pit_clocks_per_instruction)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step ||
        pit_clocks_per_instruction > XXEMUL_DOS_AUDIO_CLOCKS_PER_INSTRUCTION)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->dos_pit_programmed_limit = pit_clocks_per_instruction;
    return XXEMUL_STATUS_OK;
}

xxemul *xxemul_create(const xxemul_config *config, xxemul_status *status)
{
    cdisasm_cpu_id cpu = config ? xxemul_default_cpu(config->arch) : CDISASM_CPU_UNKNOWN;
    if (config && cpu) {
        switch (config->mode) {
#if XXEMUL_ENABLE_PPC
            case XXEMUL_MODE_PPC64_BE: case XXEMUL_MODE_PPC64_LE: cpu = CDISASM_PPC_CPU_PPC64; break;
            case XXEMUL_MODE_PPC32_VLE: cpu = CDISASM_PPC_CPU_VLE; break;
#endif
#if XXEMUL_ENABLE_MOS65XX
            case XXEMUL_MODE_MOS65XX_24: cpu = CDISASM_MOS65XX_CPU_65816; break;
#endif
#if XXEMUL_ENABLE_Z80
            case XXEMUL_MODE_Z80_24: cpu = CDISASM_Z80_CPU_EZ80_ADL; break;
#endif
        }
    }
    return xxemul_create_cpu(config, cpu, status);
}

xxemul *xxemul_create_cpu(const xxemul_config *config, uint32_t cpu_id, xxemul_status *status)
{
    xxemul *emulator;
    xxemul_config resolved;
    size_t stack_alignment;
    uint64_t stack_top;

    if (status != NULL) {
        *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (!config || !cpu_id) return NULL;
    /* Older cdisasm catalogs still resolve the retired undocumented profiles. */
    if (cpu_id == (CDISASM_CPU_GROUP_MOS65XX | 1u) || cpu_id == (CDISASM_CPU_GROUP_Z80 | 1u)) return NULL;
    resolved = *config;
    if (!resolved.arch) resolved.arch = xxemul_cpu_arch(cpu_id);
    if (!resolved.mode) resolved.mode = xxemul_default_cpu_mode(cpu_id);
    config = &resolved;
    if (!config->arch || !config->mode || config->arch != xxemul_cpu_arch(cpu_id) || config->code == NULL || config->code_size == 0 ||
        config->region_size < config->code_size || config->region_size > (size_t)LONG_MAX || !xxemul_config_addressable(config, cpu_id)) {
        return NULL;
    }
    if ((config->mode == XXEMUL_MODE_ARM_A32 || config->mode == XXEMUL_MODE_ARM_A64) && (config->entry_address & UINT64_C(3)) != 0) {
        return NULL;
    }
    if (config->arch == XXEMUL_ARCH_IA64 && (config->entry_address & UINT64_C(15))) return NULL;
    if ((config->mode == XXEMUL_MODE_ARM_T32 || config->arch == XXEMUL_ARCH_M68K || config->arch == XXEMUL_ARCH_RISCV) && (config->entry_address & UINT64_C(1)) != 0) {
        return NULL;
    }
    emulator = xxemul_allocate_cpu(config->arch, config->mode, cpu_id, config->region_address, config->region_size, status);
    if (emulator == NULL) {
        return NULL;
    }
    if (config->arch == XXEMUL_ARCH_PPC || config->arch == XXEMUL_ARCH_SPU || config->arch == XXEMUL_ARCH_MIPS) {
        unsigned alignment = 4;
#if XXEMUL_ENABLE_PPC
        if (config->arch == XXEMUL_ARCH_PPC && (emulator->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE)) alignment = 2;
#endif
#if XXEMUL_ENABLE_MIPS
        if (xxemul_mips_nano_profile(emulator)) alignment = 2;
#endif
        if (config->entry_address % alignment) {
            xxemul_destroy(emulator);
            if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
            return NULL;
        }
    }
    xx_mem_copy(emulator->region_data, config->code, config->code_size);

    stack_top = config->region_address + (uint64_t)config->region_size;
    switch (config->arch) {
#if XXEMUL_ENABLE_IA64
        case XXEMUL_ARCH_IA64: xxemul_ia64_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_PPC
        case XXEMUL_ARCH_PPC: xxemul_ppc_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_SPU
        case XXEMUL_ARCH_SPU: xxemul_spu_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_RISCV
        case XXEMUL_ARCH_RISCV: xxemul_riscv_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_SPARC
        case XXEMUL_ARCH_SPARC: xxemul_sparc_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_MOS65XX
        case XXEMUL_ARCH_MOS65XX: xxemul_mos65xx_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80: xxemul_z80_init(emulator, config->entry_address, stack_top); return emulator;
#endif
#if XXEMUL_ENABLE_M680X
        case XXEMUL_ARCH_M680X: xxemul_m680x_init(emulator, config->entry_address, stack_top); return emulator;
#endif
    }
    stack_alignment = config->arch == XXEMUL_ARCH_ARM || config->mode == XXEMUL_MODE_MIPS64 || config->mode == XXEMUL_MODE_MIPS64_BE
                          ? 16u
                          : (config->arch == XXEMUL_ARCH_MIPS
                                 ? 8u
                                 : ((config->mode == XXEMUL_MODE_X86_16 || config->arch == XXEMUL_ARCH_M68K) ? 2u : (config->mode == XXEMUL_MODE_X86_32 ? 4u : 8u)));
    stack_top &= ~((uint64_t)stack_alignment - UINT64_C(1));

    if (config->arch == XXEMUL_ARCH_X86) {
        emulator->x86.ip = config->entry_address;
        emulator->x86.flags = UINT64_C(2);
        emulator->x86.gpr[XXEMUL_X86_RSP] = stack_top;
    } else if (config->arch == XXEMUL_ARCH_M68K) {
        emulator->m68k.pc = (uint32_t)config->entry_address;
        emulator->m68k.a[7] = emulator->m68k.usp = (uint32_t)stack_top;
        emulator->m68k.ssp = (uint32_t)stack_top;
    } else if (config->arch == XXEMUL_ARCH_MIPS) {
        if (config->mode == XXEMUL_MODE_MIPS64 || config->mode == XXEMUL_MODE_MIPS64_BE) {
            emulator->mips64.pc = config->entry_address;
            emulator->mips64.gpr[29] = stack_top;
        } else {
            emulator->mips.pc = (uint32_t)config->entry_address;
            emulator->mips.gpr[29] = (uint32_t)stack_top;
        }
    } else {
        emulator->arm.pc = config->entry_address;
        emulator->arm.sp = stack_top;
        /* CPSR.T must agree with the execution state selected by the mode. */
        if (config->mode == XXEMUL_MODE_ARM_T32) emulator->arm.pstate |= UINT32_C(0x20);
    }

    if (status != NULL) {
        *status = XXEMUL_STATUS_OK;
    }
    return emulator;
}

/* Labels are metadata only. Preserve loadability when the optional index
 * reaches its budget. Aliases at one address retain input order. */
typedef struct {
    uint32_t address;
    unsigned order;
    char *qualified;
} m68k_label;

typedef struct xxemul_m68k_labels {
    m68k_label *items;
    unsigned count, capacity;
    size_t bytes;
} xxemul_m68k_labels;

void xxemul_m68k_add_label(xxemul *e, uint32_t address, const char *scope, const uint8_t *text, size_t length)
{
    size_t n = 0, prefix = strlen(scope);
    while (n < length && n < 1024 && text[n]) {
        if (text[n] < 32 || text[n] == 127 || text[n] == '!') return;
        ++n;
    }
    if (!n || n == 1024) return;
    if (!e->m68k_labels) e->m68k_labels = calloc(1, sizeof(*e->m68k_labels));
    xxemul_m68k_labels *table = e->m68k_labels;
    if (!table || table->count == 65536 || table->bytes + prefix + n + 2 > 4u * 1024u * 1024u) return;
    if (table->count == table->capacity) {
        unsigned capacity = table->capacity ? table->capacity * 2 : 32;
        m68k_label *items = realloc(table->items, capacity * sizeof(*items));
        if (!items) return;
        table->items = items;
        table->capacity = capacity;
    }
    char *qualified = malloc(prefix + n + 2);
    if (!qualified) return;
    memcpy(qualified, scope, prefix);
    qualified[prefix] = '!';
    memcpy(qualified + prefix + 1, text, n);
    qualified[prefix + n + 1] = 0;
    table->bytes += prefix + n + 2;
    unsigned order = table->count++;
    table->items[order] = (m68k_label){address, order, qualified};
}

static int m68k_label_compare(const void *left, const void *right)
{
    const m68k_label *a = left, *b = right;
    if (a->address != b->address) return a->address < b->address ? -1 : 1;
    return (a->order > b->order) - (a->order < b->order);
}

void xxemul_m68k_finish_labels(xxemul *e)
{
    xxemul_m68k_labels *table = e->m68k_labels;
    if (table && table->count > 1) qsort(table->items, table->count, sizeof(*table->items), m68k_label_compare);
}

static const char *m68k_label_at(const xxemul_m68k_labels *table, uint64_t address)
{
    unsigned lo = 0, hi = table->count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (table->items[mid].address < address) lo = mid + 1;
        else hi = mid;
    }
    return lo < table->count && table->items[lo].address == address ? table->items[lo].qualified : NULL;
}

void xxemul_destroy(xxemul *emulator)
{
    if (emulator == NULL) {
        return;
    }
    if (emulator->m68k_labels) {
        xxemul_m68k_labels *table = emulator->m68k_labels;
        for (unsigned i = 0; i < table->count; ++i) free(table->items[i].qualified);
        free(table->items);
        free(table);
    }
#if XXEMUL_ENABLE_AMIGAOS
    xxemul_amigaos_destroy(emulator->amigaos);
#endif
#if XXEMUL_ENABLE_ATARIST
    xxemul_atari_destroy(emulator->atari);
#endif
    if (XXEMUL_ENABLE_WINDOWS) xxemul_windows_destroy(emulator->windows);
#if XXEMUL_ENABLE_ELF
    xxemul_elf_primary_destroy(emulator);
    xxemul_linux_destroy(emulator->linux_process);
#endif
    free(emulator->linux_root);
#if XXEMUL_ENABLE_DARWIN
    xxemul_darwin_destroy(emulator->darwin);
#endif
#if XXEMUL_ENABLE_OS2
    xxemul_os2_destroy(emulator->os2);
#endif
#if XXEMUL_ENABLE_WIN16
    xxemul_win16_destroy(emulator->win16);
#endif
    for (size_t i = 0; i < emulator->pending_windows_image_count; ++i) free(emulator->pending_windows_images[i].path);
    for (size_t i = 0; i < 26u; ++i) free(emulator->pending_windows_drives[i]);
#if XXEMUL_ENABLE_MSDOS
    xxemul_dos_files_stop(emulator);
    for (size_t i = 0; i < 2u; ++i) if (emulator->dos_floppy[i]) xx_io_close(emulator->dos_floppy[i]);
#endif
    if (emulator->dos_printer_file) { fclose((FILE *)emulator->dos_printer_file); emulator->dos_printer_file = NULL; }
    xxemul_net_destroy(emulator);
    if (emulator->dos_ems) { free(emulator->dos_ems->mem); free(emulator->dos_ems); }
    if (emulator->dos_xms) { size_t hi; for (hi = 0; hi < XXEMUL_XMS_HANDLES; ++hi) free(emulator->dos_xms->handle[hi].mem); free(emulator->dos_xms); }
    xx_mem_free(emulator->audio);
    xx_mem_free(emulator->vga_planar);
    xx_mem_free(emulator->x86_decode_cache);
#if XXEMUL_ENABLE_M68K
    xx_mem_free(emulator->m68k_fast_cache);
#endif
    xx_mem_free(emulator->region_data);
    xx_mem_free(emulator);
}

xxemul_status xxemul_post_window_message(xxemul *emulator, uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam)
{
    if (!XXEMUL_ENABLE_WINDOWS) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (!emulator || !emulator->windows || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return xxemul_windows_post_input(emulator->windows, window, message, wparam, lparam);
}

#if !XXEMUL_ENABLE_WIN16
int xxemul_win16_render_screen(const xxemul *emulator, uint32_t *pixels, int *arrow)
{
    (void)emulator;
    (void)pixels;
    (void)arrow;
    return 0;
}

xxemul_status xxemul_win16_set_real_time(xxemul *emulator, int enabled)
{
    (void)emulator;
    (void)enabled;
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
}

xxemul_status xxemul_win16_device_input(xxemul *emulator, const xxemul_input_event *event)
{
    (void)emulator;
    (void)event;
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
}

int xxemul_win16_get_dialog(const xxemul *emulator, xxemul_win16_dialog *dialog)
{
    (void)emulator;
    (void)dialog;
    return 0;
}

int xxemul_win16_get_window(const xxemul *emulator, xxemul_win16_dialog *window)
{
    (void)emulator;
    (void)window;
    return 0;
}

xxemul_status xxemul_win16_respond_dialog(xxemul *emulator, uint16_t button_id)
{
    (void)emulator;
    (void)button_id;
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
}
#endif

xxemul_status xxemul_windows_enable_display(xxemul *emulator)
{
#if XXEMUL_ENABLE_WINDOWS
    if (!emulator || !emulator->windows || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_windows_device_enable(emulator->windows);
    return XXEMUL_STATUS_OK;
#else
    (void)emulator;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
}

xxemul_status xxemul_windows_publish_video(xxemul *emulator, xxemul_devices *devices)
{
#if XXEMUL_ENABLE_WINDOWS
    if (!emulator || !devices || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->windows) return xxemul_windows_device_frame(emulator->windows, devices);
#else
    (void)emulator;
    (void)devices;
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_os2_publish_video(xxemul *emulator, xxemul_devices *devices)
{
    if (!emulator || !devices || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_OS2
    if (emulator->os2) return xxemul_os2_device_frame(emulator->os2, devices);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_device_input(xxemul *emulator, const xxemul_input_event *event)
{
#if XXEMUL_ENABLE_WINDOWS
    if (!emulator || !event || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->windows) return xxemul_windows_device_event(emulator->windows, event);
#else
    (void)emulator;
    (void)event;
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_drop_files(xxemul *emulator, int32_t x, int32_t y,
                                        const char *const *paths, size_t count)
{
#if XXEMUL_ENABLE_WINDOWS
    if (!emulator || !paths || count == 0u || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->windows) return xxemul_windows_drop_event(emulator->windows, x, y, paths, count);
#else
    (void)emulator;
    (void)x;
    (void)y;
    (void)paths;
    (void)count;
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_snapshot(xxemul *emulator, xxemul_windows_gui_object *out, size_t capacity, size_t *count)
{
    if (!count) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *count = 0;
    if (!emulator || (!out && capacity) || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_snapshot(emulator->windows, out, capacity, count);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_input(xxemul *emulator, const char *uuid, const xxemul_input_event *event)
{
    if (!emulator || !event || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_event(emulator->windows, uuid, event);
#else
    (void)uuid;
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_activate(xxemul *emulator, const char *uuid)
{
    if (!emulator || !uuid || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_activate(emulator->windows, uuid);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_request_close(xxemul *emulator, const char *uuid)
{
    if (!emulator || !uuid || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_request_close(emulator->windows, uuid);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_set_check_state(xxemul *emulator, const char *uuid, unsigned state)
{
    if (!emulator || !uuid || emulator->in_step || state > 2u) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_set_check_state(emulator->windows, uuid, state);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_create(xxemul *emulator, const xxemul_windows_gui_create_options *options,
                                       char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE])
{
    if (!emulator || !options || !uuid || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_create(emulator->windows, options, uuid);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_windows_gui_destroy(xxemul *emulator, const char *uuid)
{
    if (!emulator || !uuid || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_object_destroy(emulator->windows, uuid);
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status xxemul_windows_native_name(const char *name, char out[XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY])
{
    size_t i, length;
    int dot = 0;
    if (!name || !*name) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (i = 0u; i < XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!c) break;
        if (i == XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY - 1u || c < 0x20u || c > 0x7eu || strchr("\\/:*?\"<>|", c)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        out[i] = (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        if (c == '.') dot = 1;
    }
    length = i;
    out[length] = '\0';
    if (!dot) {
        if (length + 4u >= XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY) return XXEMUL_STATUS_INVALID_ARGUMENT;
        memcpy(out + length, ".dll", 5u);
        length += 4u;
    }
    if (length <= 4u || strcmp(out + length - 4u, ".dll")) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!strcmp(out, "ntdll.dll") || !strcmp(out, "kernel32.dll") || !strcmp(out, "kernelbase.dll") || !strcmp(out, "coredll.dll") || !strncmp(out, "api-ms-", 7u) ||
        !strncmp(out, "ext-ms-", 7u))
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_validate_windows_native_dlls(const char *const *names, size_t count)
{
    char normalized[XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY];
    size_t i;
    xxemul_status status;
    if (!XXEMUL_ENABLE_WINDOWS && count) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (count > XXEMUL_WINDOWS_NATIVE_DLL_MAX_NAMES || (count && !names)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (i = 0u; i < count; ++i)
        if ((status = xxemul_windows_native_name(names[i], normalized)) != XXEMUL_STATUS_OK) return status;
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_set_windows_native_dlls(xxemul *emulator, const char *const *names, size_t count)
{
    char copied[XXEMUL_WINDOWS_NATIVE_DLL_MAX_NAMES][XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY] = {{0}};
    size_t i, j, used = 0u;
    xxemul_status status;
    if (!emulator || emulator->windows || emulator->linux_process || emulator->in_step || emulator->windows_native_policy_locked) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (count && (emulator->arch != XXEMUL_ARCH_X86 || (emulator->mode != XXEMUL_MODE_X86_32 && emulator->mode != XXEMUL_MODE_X86_64)))
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    status = xxemul_validate_windows_native_dlls(names, count);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0u; i < count; ++i) {
        char normalized[XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY];
        (void)xxemul_windows_native_name(names[i], normalized);
        for (j = 0u; j < used && strcmp(copied[j], normalized); ++j) {
        }
        if (j == used) memcpy(copied[used++], normalized, strlen(normalized) + 1u);
    }
    memcpy(emulator->windows_native_dlls, copied, sizeof(copied));
    emulator->windows_native_dll_count = (uint8_t)used;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_windows_activation_context(xxemul *emulator, int enabled)
{
    if (!emulator || (enabled != 0 && enabled != 1) || emulator->windows || emulator->linux_process || emulator->in_step || emulator->windows_native_policy_locked)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS && enabled) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (enabled && (emulator->arch != XXEMUL_ARCH_X86 || (emulator->mode != XXEMUL_MODE_X86_32 && emulator->mode != XXEMUL_MODE_X86_64)))
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_default_actctx = (uint8_t)enabled;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_windows_api_set_compatibility(xxemul *emulator, int enabled)
{
    if (!emulator || (enabled != 0 && enabled != 1) || emulator->windows || emulator->linux_process || emulator->in_step || emulator->windows_native_policy_locked)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS && enabled) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_api_set_compatibility = (uint8_t)enabled;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_start_process(xxemul *emulator, xxemul_image_format format, const char *program_path, const char *working_directory, int argc,
                                   const char *const *argv)
{
    xxemul_status status = XXEMUL_STATUS_INVALID_ARGUMENT;

    if (emulator == NULL || program_path == NULL ||
        (working_directory == NULL && format != XXEMUL_IMAGE_COM && format != XXEMUL_IMAGE_MZ) ||
        argc < 0 || (argc > 0 && argv == NULL) || emulator->windows != NULL ||
        emulator->linux_process != NULL || emulator->amigaos != NULL) {
        return status;
    }
    if ((emulator->windows_native_dll_count || emulator->windows_default_actctx) && format != XXEMUL_IMAGE_PE32 && format != XXEMUL_IMAGE_PE64)
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
#if XXEMUL_ENABLE_WINDOWS
    /* Convenience for the CLI and scripts: XXEMUL_NATIVE_DLLS=a.dll;b.dll
     * maps real guest-side DLLs (mfc80u.dll, msvbvm60.dll, ...) before the
     * Windows loader binds imports. */
    if ((format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64) && emulator->windows_native_dll_count == 0u) {
        const char *env = getenv("XXEMUL_NATIVE_DLLS");
        if (env != NULL && env[0] != '\0' && strlen(env) < 512u) {
            char buffer[512];
            const char *names[16];
            size_t count = 0u;
            char *cursor;
            memcpy(buffer, env, strlen(env) + 1u);
            cursor = buffer;
            while (*cursor != '\0' && count < sizeof(names) / sizeof(names[0])) {
                char *separator = strpbrk(cursor, ";,");
                if (separator != NULL) *separator = '\0';
                if (*cursor != '\0') names[count++] = cursor;
                if (separator == NULL) break;
                cursor = separator + 1;
            }
            {
                xxemul_status native_status = xxemul_set_windows_native_dlls(emulator, names, count);
                if (getenv("XXEMUL_WIN_TRACE") != NULL)
                    fprintf(stderr, "[xxemul native] env list count=%u status=%d\n", (unsigned)count, (int)native_status);
            }
        }
    }
    /* Convenience for the CLI: XXEMUL_DEFAULT_ACTCTX=1 installs the synthetic
     * SxS activation context. VC8 CRT startup (msvcr80/mfc80) aborts with
     * R6034 without one, because it cannot find the Microsoft.VC80.CRT
     * assembly in the process manifest. */
    if ((format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64) && !emulator->windows_default_actctx) {
        const char *actctx = getenv("XXEMUL_DEFAULT_ACTCTX");
        if (actctx != NULL && (actctx[0] == '1' || actctx[0] == 'y' || actctx[0] == 'Y')) {
            xxemul_status actctx_status = xxemul_set_windows_activation_context(emulator, 1);
            if (getenv("XXEMUL_WIN_TRACE") != NULL)
                fprintf(stderr, "[xxemul actctx] env enable status=%d\n", (int)actctx_status);
        }
    }
    if ((format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64) && !emulator->windows_api_set_compatibility) {
        const char *compatibility = getenv("XXEMUL_API_SET_COMPATIBILITY");
        if (compatibility && (compatibility[0] == '1' || compatibility[0] == 'y' || compatibility[0] == 'Y'))
            (void)xxemul_set_windows_api_set_compatibility(emulator, 1);
    }
#endif
    emulator->windows_native_policy_locked = 1u;
#if XXEMUL_ENABLE_WIN16
    if (format == XXEMUL_IMAGE_WINDOWS_NE) {
        return emulator->win16 ? xxemul_win16_start(emulator->win16, program_path, working_directory, argc, argv) : XXEMUL_STATUS_INVALID_IMAGE;
    }
    if (emulator->win16) return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
#if XXEMUL_ENABLE_OS2
    if (format == XXEMUL_IMAGE_OS2_LX) {
        return emulator->os2 ? xxemul_os2_start(emulator->os2, program_path, working_directory, argc, argv) : XXEMUL_STATUS_INVALID_IMAGE;
    }
    if (emulator->os2 != NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
    if (format == XXEMUL_IMAGE_S19_6800 || format == XXEMUL_IMAGE_S19_6809 || format == XXEMUL_IMAGE_CBM_PRG) {
        if (format == XXEMUL_IMAGE_CBM_PRG ? !emulator->cbm_prg_loaded : emulator->s19_format != format)
            return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return argc <= 1 ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
    }
#if XXEMUL_ENABLE_ATARIST
    if (format == XXEMUL_IMAGE_ATARI_PRG) return xxemul_atarist_start(emulator, program_path, working_directory, argc, argv);
#endif
#if XXEMUL_ENABLE_AMIGAOS
    if (format == XXEMUL_IMAGE_AMIGA_HUNK) return xxemul_amigaos_start(emulator, program_path, working_directory, argc, argv);
#endif
    if (format >= XXEMUL_IMAGE_MACHO_I386 && format <= XXEMUL_IMAGE_MACHO_ARM64E) {
        if (emulator->macho_selected_format != format) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        format = format <= XXEMUL_IMAGE_MACHO_ARM ? XXEMUL_IMAGE_MACHO32 : XXEMUL_IMAGE_MACHO64;
    }
#if XXEMUL_ENABLE_DARWIN
    if (format == XXEMUL_IMAGE_MACHO32 || format == XXEMUL_IMAGE_MACHO64) {
        if (!emulator->darwin) {
            if (emulator->standalone_macho != format) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            if (argc > 1) return XXEMUL_STATUS_INVALID_ARGUMENT;
            /* No host ABI populates this stack. Leave a readable, aligned
             * argument area above SP for leaf routines and the stack view. */
            uint64_t sp = (emulator->region_address + emulator->region_size - 256u) & ~UINT64_C(15);
            if (emulator->arch == XXEMUL_ARCH_ARM) emulator->arm.sp = sp;
            else emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
            return XXEMUL_STATUS_OK;
        }
        return xxemul_darwin_start(emulator->darwin, program_path, working_directory, argc, argv);
    }
    if (emulator->darwin != NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
    if (XXEMUL_ENABLE_WINDOWS && (format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64)) {
        size_t skip = argc > 0 ? 1u : 0u;
#if XXEMUL_ENABLE_IA64
        if (emulator->arch == XXEMUL_ARCH_IA64) {
            /* Keep failed partial IA-64 initialization transactional. The
             * Windows builder writes TEB/PEB and import data into this region
             * before it knows whether the restricted image is supported. */
            xxemul_ia64_state before = emulator->ia64;
            uint8_t *saved = (uint8_t *)xx_mem_alloc(emulator->region_size);
            if (!saved) return XXEMUL_STATUS_OUT_OF_MEMORY;
            xx_mem_copy(saved, emulator->region_data, emulator->region_size);
            emulator->windows = xxemul_windows_create(emulator, program_path, working_directory, argv == NULL ? NULL : argv + skip,
                                                       (size_t)argc - skip, &status);
            if (!emulator->windows) {
                xx_mem_copy(emulator->region_data, saved, emulator->region_size);
                emulator->ia64 = before;
            }
            xx_mem_free(saved);
            if (emulator->windows != NULL) xxemul_windows_apply_pending_images(emulator);
            return emulator->windows == NULL ? status : XXEMUL_STATUS_OK;
        }
#endif
        emulator->windows = xxemul_windows_create(emulator, program_path, working_directory, argv == NULL ? NULL : argv + skip, (size_t)argc - skip, &status);
        if (emulator->windows != NULL) xxemul_windows_apply_pending_images(emulator);
        return emulator->windows == NULL ? status : XXEMUL_STATUS_OK;
    }
#if XXEMUL_ENABLE_ELF
    if (format == XXEMUL_IMAGE_ELF32 || format == XXEMUL_IMAGE_ELF64) {
        /* Standalone SPU programs have no guest OS or Linux argv stack. */
        if (emulator->arch == XXEMUL_ARCH_SPU) {
            if (format != XXEMUL_IMAGE_ELF32) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return argc <= 1 ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
        }
        emulator->linux_process = xxemul_linux_create(emulator, program_path, working_directory, argc, argv);
        if (emulator->linux_process == NULL) return XXEMUL_STATUS_INVALID_IMAGE;
        xxemul_linux_set_output(emulator->linux_process, xxemul_linux_output_bridge, emulator);
        if (emulator->elf_primary != NULL) {
            status = xxemul_elf_primary_start(emulator);
            if (status != XXEMUL_STATUS_OK) {
                xxemul_linux_destroy(emulator->linux_process);
                emulator->linux_process = NULL;
            }
            return status;
        }
        return XXEMUL_STATUS_OK;
    }
#endif
#if XXEMUL_ENABLE_MSDOS
    if (format == XXEMUL_IMAGE_COM || format == XXEMUL_IMAGE_MZ) {
        return xxemul_dos_files_start(emulator, working_directory, program_path, (size_t)argc - (argc > 0 ? 1u : 0u), argc > 0 ? argv + 1 : NULL);
    }
#endif
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
}

xxemul_status xxemul_dos_mount_floppy(xxemul *emulator, char drive, const char *path)
{
#if XXEMUL_ENABLE_MSDOS
    if (!emulator || !emulator->dos_mode) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_dos_attach_floppy(emulator, drive, path);
#else
    (void)emulator;
    (void)drive;
    (void)path;
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
#endif
}

xxemul_status xxemul_dos_mount_drive(xxemul *emulator, char drive, const char *host_directory)
{
    if (!emulator || !host_directory || !*host_directory || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_MSDOS
    if (!emulator->dos_mode) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_dos_files_mount(emulator, drive, host_directory);
#else
    (void)drive;
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
#endif
}

xxemul_status xxemul_dos_mount_image(xxemul *emulator, char drive, const char *image_path, int writable)
{
    if (!emulator || !image_path || !*image_path || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_MSDOS
    if (!emulator->dos_mode) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_dos_files_mount_image(emulator, drive, image_path, writable);
#else
    (void)drive;
    (void)writable;
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
#endif
}

xxemul_status xxemul_console_set_mode(xxemul *emulator, xxemul_console_mode mode)
{
    if (!emulator || emulator->in_step || (unsigned)mode > XXEMUL_CONSOLE_DEVICE) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!xxemul_console_program(emulator)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    /* A short file can reach EOF before the guest's first read. */
    if (mode != XXEMUL_CONSOLE_ENDED) {
        emulator->console_redirected = mode == XXEMUL_CONSOLE_INTERACTIVE ? 0u : (uint8_t)mode;
        emulator->console_input_sized = 0u;
        if (mode == XXEMUL_CONSOLE_FILE || mode == XXEMUL_CONSOLE_DEVICE) mode = XXEMUL_CONSOLE_LIVE;
    }
    emulator->console_pending = 0u;
    emulator->console_mode = (uint8_t)mode;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_console_set_input_size(xxemul *emulator, uint64_t size, uint64_t position)
{
    if (!emulator || emulator->in_step || emulator->console_redirected != XXEMUL_CONSOLE_FILE || position > size)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->console_input_sized = 1u;
    emulator->console_input_size = size;
    emulator->console_input_base = position;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_console_set_output_redirected(xxemul *emulator, int out_redirected, int err_redirected)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->output_kind[0] = (unsigned)out_redirected <= XXEMUL_OUTPUT_DEVICE ? (uint8_t)out_redirected : XXEMUL_OUTPUT_FILE;
    emulator->output_kind[1] = (unsigned)err_redirected <= XXEMUL_OUTPUT_DEVICE ? (uint8_t)err_redirected : XXEMUL_OUTPUT_FILE;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_console_set_file_callback(xxemul *emulator, xxemul_console_file_callback callback, void *context)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->console_file = callback;
    emulator->console_file_context = context;
    return XXEMUL_STATUS_OK;
}

int xxemul_console_program(const xxemul *emulator)
{
    if (!emulator) return 0;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) return xxemul_windows_is_console(emulator->windows) ? 2 : 0;
#endif
#if XXEMUL_ENABLE_AMIGAOS
    if (emulator->amigaos) return 1;
#endif
#if XXEMUL_ENABLE_ATARIST
    if (emulator->atari) return xxemul_atari_console(emulator->atari);
#endif
    return emulator->os2 || emulator->linux_process || emulator->darwin;
}

int xxemul_console_signals(const xxemul *emulator)
{
#if XXEMUL_ENABLE_ELF
    if (emulator && emulator->linux_process) return xxemul_console_interactive(emulator) && xxemul_linux_job_control(emulator->linux_process);
#endif
    (void)emulator;
    return 0;
}

int xxemul_console_interactive(const xxemul *emulator)
{
    return emulator->console_mode == XXEMUL_CONSOLE_INTERACTIVE;
}

void xxemul_console_edit(xxemul *emulator, size_t size, const char *newline, int raw, xxemul_console_echo echo, void *context)
{
    const size_t capacity = sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]);
    /* Without lines only the keys that were asked for: the next reader may want a line. */
    while (!emulator->console_ready && emulator->key_count && !(raw && (size_t)(emulator->console_size - emulator->console_taken) >= size)) {
        uint8_t key = (uint8_t)emulator->key_queue[emulator->key_head];
        int after_cr = emulator->console_after_cr;
        emulator->key_head = (uint8_t)((emulator->key_head + 1u) % capacity);
        --emulator->key_count;
        if (!key) continue; /* arrows and function keys have no character */
        emulator->console_after_cr = key == '\r';
        if (key == '\n' && after_cr) continue;
        if (key == '\r' || key == '\n') {
            size_t length = strlen(newline);
            memcpy(emulator->console_line + emulator->console_size, newline, length);
            emulator->console_size = (uint16_t)(emulator->console_size + length);
            if (echo) echo(context, (const uint8_t *)"\r\n", 2u);
            emulator->console_ready = !raw;
        } else if (!raw && (key == '\b' || key == 127)) {
            if (!emulator->console_size) continue;
            --emulator->console_size;
            if (echo) echo(context, (const uint8_t *)"\b \b", 3u);
        } else if (!raw && key == 4) { /* Ctrl+D: hand over the line as it is; an empty one is end of file */
            emulator->console_ready = 1;
        } else {
            emulator->console_line[emulator->console_size++] = key;
            if (echo) echo(context, &key, 1u);
        }
        if (emulator->console_size > sizeof(emulator->console_line) - 4u) emulator->console_ready = 1;
    }
}

xxemul_status xxemul_console_read(xxemul *emulator, uint8_t *bytes, size_t size, const char *newline, int raw,
                                  xxemul_console_echo echo, void *context, size_t *count)
{
    *count = 0;
    if (!size) return XXEMUL_STATUS_OK;
    emulator->console_used = 1;
    xxemul_console_edit(emulator, size, newline, raw, echo, context);
    if (!emulator->console_ready && !(raw && emulator->console_size)) {
        int ended = emulator->console_mode == XXEMUL_CONSOLE_ENDED ||
                    (emulator->console_mode == XXEMUL_CONSOLE_DEFAULT && !emulator->windows && !emulator->os2);
        if (!ended) return XXEMUL_STATUS_INPUT_REQUIRED;
    }
    *count = (size_t)(emulator->console_size - emulator->console_taken);
    if (*count > size) *count = size;
    memcpy(bytes, emulator->console_line + emulator->console_taken, *count);
    emulator->console_taken = (uint16_t)(emulator->console_taken + *count);
    if (emulator->console_taken == emulator->console_size) {
        emulator->console_taken = emulator->console_size = 0;
        emulator->console_ready = 0;
    } else {
        emulator->console_ready = 1;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_push_console_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code)
{
    if (!emulator || !emulator->windows) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return xxemul_console_push_key(emulator, ascii, scan_code);
}

xxemul_status xxemul_console_push_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code)
{
    if (!emulator || emulator->in_step ||
        (!ascii && !scan_code && !(emulator->windows && emulator->console_mode == XXEMUL_CONSOLE_LIVE)))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->console_pending = 0u;
    if (emulator->key_count == sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0])) {
        if ((ascii == 3u || ascii == 26u || ascii == 28u) && xxemul_console_signals(emulator)) {
            --emulator->key_count; /* a signal key gets through to a program that reads nothing */
            emulator->key_queue[(emulator->key_head + emulator->key_count++) % (sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]))] = ascii;
            return XXEMUL_STATUS_OK;
        }
        if (emulator->windows && emulator->console_redirected &&
            !(XXEMUL_ENABLE_WINDOWS && xxemul_windows_take_input(emulator->windows))) {
            emulator->console_pending = 1u;
            return XXEMUL_STATUS_LIMIT_REACHED;
        }
        if (!emulator->console_redirected && (!emulator->windows || emulator->console_used)) return XXEMUL_STATUS_LIMIT_REACHED;
        if (emulator->key_count) {
            /* It has only read its windows so far: keep the latest keys. */
            emulator->key_head = (uint8_t)((emulator->key_head + 1u) % (sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0])));
            --emulator->key_count;
        }
    }
    size_t tail = (emulator->key_head + emulator->key_count) % (sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]));
    emulator->key_queue[tail] = (uint16_t)(ascii | ((uint16_t)scan_code << 8u));
    ++emulator->key_count;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_scratch_enable(xxemul *emulator, const xxemul_windows_scratch_config *config)
{
    if (!emulator || !config || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_enable(emulator->windows, config);
}

xxemul_status xxemul_windows_scratch_visit(xxemul *emulator, xxemul_windows_scratch_visitor visitor, void *user)
{
    if (!emulator || !visitor) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_visit(emulator->windows, visitor, user);
}

xxemul_status xxemul_windows_scratch_list(xxemul *emulator, const char *guest_directory,
                                          xxemul_windows_scratch_file_visitor visitor, void *user)
{
    if (!emulator || !guest_directory || !*guest_directory || !visitor || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_list(emulator->windows, guest_directory, visitor, user);
}

xxemul_status xxemul_windows_registry_visit(xxemul *emulator, xxemul_windows_registry_visitor visitor, void *user)
{
    if (!emulator || !visitor || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_registry_process_visit(emulator->windows, visitor, user);
}

xxemul_status xxemul_windows_scratch_validate_host_path(xxemul *emulator, const char *path)
{
    if (!emulator || !path || !*path || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_validate_host_path(emulator->windows, path);
}

xxemul_status xxemul_windows_scratch_require_fresh(xxemul *emulator, const char *guest_directory)
{
    if (!emulator || !guest_directory || !*guest_directory || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_require_fresh(emulator->windows, guest_directory);
}

xxemul_status xxemul_windows_scratch_commit(xxemul *emulator, const char *destination)
{
    if (!emulator || !destination || !*destination || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_commit(emulator->windows, destination);
}

xxemul_status xxemul_windows_scratch_discard(xxemul *emulator)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_scratch_process_discard(emulator->windows);
}

xxemul_status xxemul_windows_set_registry_file(xxemul *emulator, const char *path)
{
    if (!emulator || (path && !*path) || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_attach_registry_file(emulator->windows, path);
}

xxemul_status xxemul_windows_set_version(xxemul *emulator, xxemul_windows_version version)
{
    if (!emulator || emulator->in_step || emulator->windows || (unsigned)version > (unsigned)XXEMUL_WINDOWS_VERSION_11) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if ((version == XXEMUL_WINDOWS_VERSION_95 || version == XXEMUL_WINDOWS_VERSION_98) &&
        (emulator->arch != XXEMUL_ARCH_X86 || emulator->mode != XXEMUL_MODE_X86_32)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if ((version == XXEMUL_WINDOWS_VERSION_XP || version == XXEMUL_WINDOWS_VERSION_7) && emulator->arch == XXEMUL_ARCH_ARM) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_version = (uint8_t)version;
    emulator->windows_error[0] = '\0';
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_set_command_line(xxemul *emulator, const char *arguments)
{
    if (!emulator || emulator->in_step || !arguments) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (!emulator->windows) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return xxemul_windows_command_line(emulator->windows, arguments) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
#else
    return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
#endif
}

xxemul_status xxemul_windows_set_dep(xxemul *emulator, xxemul_windows_dep dep)
{
    if (!emulator || emulator->in_step || (unsigned)dep > (unsigned)XXEMUL_WINDOWS_DEP_ON) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_dep = (uint8_t)dep;
    if (emulator->windows) xxemul_windows_apply_dep(emulator->windows);
    return XXEMUL_STATUS_OK;
}

void xxemul_windows_analysis_profile_default(xxemul_windows_analysis_profile *profile)
{
    if (!profile) return;
    memset(profile, 0, sizeof(*profile));
    profile->epoch_unix = INT64_C(1704067200); /* 2024-01-01 00:00:00 UTC. */
    profile->uuid_seed = UINT64_C(0x4d595df4d0f33173);
}

xxemul_status xxemul_set_windows_analysis_profile(xxemul *emulator, const xxemul_windows_analysis_profile *profile)
{
    xxemul_windows_analysis_profile selected;
    if (!emulator || emulator->in_step || emulator->windows) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (!profile) xxemul_windows_analysis_profile_default(&selected);
    else selected = *profile;
    if (selected.deterministic != 0 && selected.deterministic != 1) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (selected.deterministic && (selected.epoch_unix < 0 || selected.epoch_unix > INT64_C(253402300799) ||
        selected.timezone_bias_minutes < -1440 || selected.timezone_bias_minutes > 1440)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->windows_analysis_profile = selected;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_windows_analysis_profile(const xxemul *emulator, xxemul_windows_analysis_profile *profile)
{
    if (!emulator || !profile) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    *profile = emulator->windows_analysis_profile;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_set_guest_administrator(xxemul *emulator, int enabled)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_guest_administrator = enabled != 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_set_native_amd64(xxemul *emulator, int enabled)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows || emulator->arch != XXEMUL_ARCH_X86)
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_native_amd64 = enabled != 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_set_managed_limit(xxemul *emulator, uint64_t instructions)
{
    if (!emulator || emulator->in_step || !instructions) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_managed_limit = instructions;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_export_registry(xxemul *emulator, const char *guest_directory)
{
    if (!emulator || !guest_directory || !*guest_directory || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS || !emulator->windows) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_windows_export_registry_file(emulator->windows, guest_directory);
}

xxemul_status xxemul_set_guest_environment(xxemul *emulator, const char *name, const char *value)
{
    if (emulator == NULL || name == NULL || name[0] == '\0' || strchr(name, '=') != NULL || value == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
#if XXEMUL_ENABLE_MSDOS
    if (emulator->dos_mode) return xxemul_dos_set_guest_environment(emulator, name, value);
#endif
#if XXEMUL_ENABLE_OS2
    if (emulator->os2 != NULL) return xxemul_os2_set_environment(emulator->os2, name, value);
#endif
    if (!XXEMUL_ENABLE_WINDOWS || emulator->windows == NULL) {
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    return xxemul_windows_set_environment(emulator->windows, name, value);
}

xxemul_status xxemul_os2_push_key(xxemul *emulator, uint8_t ascii)
{
    return xxemul_os2_push_key_event(emulator, ascii, 0u);
}

xxemul_status xxemul_os2_push_key_event(xxemul *emulator, uint8_t ascii, uint8_t scan_code)
{
    if (!XXEMUL_ENABLE_OS2 || !emulator || !emulator->os2) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->key_count == sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0])) return XXEMUL_STATUS_LIMIT_REACHED;
    emulator->key_queue[(emulator->key_head + emulator->key_count) % (sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]))] =
        (uint16_t)(ascii | ((uint16_t)scan_code << 8u));
    ++emulator->key_count;
    return XXEMUL_STATUS_OK;
}

int xxemul_process_exit_code(const xxemul *emulator)
{
    if (emulator == NULL) return -1;
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows != NULL) return (int)xxemul_windows_exit_code(emulator->windows);
#if XXEMUL_ENABLE_ELF
    if (emulator->linux_process != NULL) return xxemul_linux_exit_code(emulator->linux_process);
#endif
#if XXEMUL_ENABLE_DARWIN
    if (emulator->darwin != NULL) return xxemul_darwin_exit_code(emulator->darwin);
#endif
#if XXEMUL_ENABLE_OS2
    if (emulator->os2 != NULL) return xxemul_os2_exit_code(emulator->os2);
#endif
#if XXEMUL_ENABLE_WIN16
    if (emulator->win16) return emulator->win16->exit_code;
#endif
    if (emulator->arch == XXEMUL_ARCH_SPU && emulator->halted) {
        /* Conventional libspe exit STOP 0x20xx. Keep other STOP codes intact. */
        unsigned code = emulator->spu.stop_code;
        return (int)((code & 0x3f00u) == 0x2000u ? code & 0xffu : code);
    }
    if (emulator->s19_format && emulator->halted) return emulator->m680x.a;
    if (emulator->cbm_prg_loaded && emulator->halted) return emulator->mos65xx.a & 255;
#if XXEMUL_ENABLE_ATARIST
    if (emulator->atari) return xxemul_atari_exit_code(emulator->atari);
#endif
#if XXEMUL_ENABLE_AMIGAOS
    if (emulator->amigaos != NULL) return xxemul_amigaos_exit_code(emulator->amigaos);
#endif
    if (XXEMUL_ENABLE_MSDOS && emulator->dos_mode) return (int)emulator->exit_code;
    return -1;
}

const char *xxemul_process_error(const xxemul *emulator)
{
#if XXEMUL_ENABLE_ELF
    const char *elf_error = xxemul_elf_primary_error(emulator);
#endif
    if (XXEMUL_ENABLE_WINDOWS && emulator != NULL && emulator->windows_error[0]) return emulator->windows_error;
#if XXEMUL_ENABLE_AMIGAOS
    if (emulator != NULL && emulator->amigaos != NULL) return xxemul_amigaos_error(emulator->amigaos);
#endif
#if XXEMUL_ENABLE_ATARIST
    if (emulator != NULL && emulator->atari) return xxemul_atari_error(emulator->atari);
#endif
#if XXEMUL_ENABLE_OS2
    if (emulator != NULL && emulator->os2 != NULL) return xxemul_os2_error(emulator->os2);
#endif
#if XXEMUL_ENABLE_WIN16
    if (emulator != NULL && emulator->win16 && emulator->win16->error[0]) return emulator->win16->error;
#endif
#if XXEMUL_ENABLE_ELF
    if (elf_error != NULL) return elf_error;
#endif
#if XXEMUL_ENABLE_DARWIN
    if (emulator == NULL || emulator->darwin == NULL) return NULL;
    return xxemul_darwin_last_error(emulator->darwin);
#else
    return NULL;
#endif
}

xxemul *xxemul_create_exec_successor(xxemul *emulator, xxemul_status *status)
{
#if XXEMUL_ENABLE_ELF
    xxemul_linux_process *previous;
    const uint8_t *image;
    const char *path;
    const char **argv = NULL;
    const char **envp = NULL;
    xxemul *successor = NULL;
    xxemul_image_format format;
    size_t image_size = 0u;
    size_t argc;
    size_t envc;
    size_t index;

    if (status != NULL) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator == NULL || emulator->linux_process == NULL) return NULL;
    previous = emulator->linux_process;
    image = xxemul_linux_exec_image(previous, &image_size);
    if (image == NULL || image_size < 5u || image[0] != 0x7fu || image[1] != 'E' || image[2] != 'L' || image[3] != 'F') return NULL;
    format = image[4] == 1u ? XXEMUL_IMAGE_ELF32 : image[4] == 2u ? XXEMUL_IMAGE_ELF64 : 0u;
    if (format == 0u) return NULL;
    argc = xxemul_linux_exec_argc(previous);
    envc = xxemul_linux_exec_envc(previous);
    if (argc > INT_MAX || envc > INT_MAX) return NULL;
    argv = (const char **)calloc(argc == 0u ? 1u : argc, sizeof(*argv));
    envp = (const char **)calloc(envc == 0u ? 1u : envc, sizeof(*envp));
    if (argv == NULL || envp == NULL) {
        if (status != NULL) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        goto done;
    }
    for (index = 0u; index < argc; ++index) argv[index] = xxemul_linux_exec_argument(previous, index);
    for (index = 0u; index < envc; ++index) envp[index] = xxemul_linux_exec_environment(previous, index);
    path = xxemul_linux_exec_path(previous);
    if (path == NULL || *path == '\0') path = argc == 0u ? "upx" : argv[0];
    successor = xxemul_create_image(format, image, image_size, status);
    if (successor == NULL) goto done;
    if (emulator->linux_root) (void)xxemul_linux_set_root(successor, emulator->linux_root);
    successor->linux_process = xxemul_linux_create_image(successor, image, image_size, path, xxemul_linux_working_directory(previous), (int)argc, argv, (int)envc, envp);
    if (successor->linux_process != NULL) {
        (void)xxemul_linux_copy_mounts(successor->linux_process, previous);
        successor->stream_output = emulator->stream_output;
        successor->stream_output_context = emulator->stream_output_context;
        successor->memory_hook = emulator->memory_hook;
        successor->memory_hook_context = emulator->memory_hook_context;
        successor->debug_traps = emulator->debug_traps;
        /* The new program keeps the terminal and what has been typed ahead. */
        memcpy(successor->key_queue, emulator->key_queue, sizeof(successor->key_queue));
        successor->key_head = emulator->key_head;
        successor->key_count = emulator->key_count;
        successor->console_mode = emulator->console_mode;
        memcpy(successor->output_kind, emulator->output_kind, sizeof(emulator->output_kind));
        successor->console_ready = emulator->console_ready;
        successor->console_after_cr = emulator->console_after_cr;
        successor->console_size = emulator->console_size;
        successor->console_taken = emulator->console_taken;
        memcpy(successor->console_line, emulator->console_line, sizeof(successor->console_line));
#if XXEMUL_ENABLE_X86
        if (emulator->arch == XXEMUL_ARCH_X86 && successor->arch == XXEMUL_ARCH_X86 &&
            !cdisasm_decode_flags_test_bit(&emulator->decode_flags, CDISASM_X86_DECODE_BIT_UNDOCUMENTED)) {
            xxemul_set_x86_undocumented_opcodes(successor, 0);
        }
#endif
        xxemul_linux_set_output(successor->linux_process, xxemul_linux_output_bridge, successor);
    }
    if (successor->linux_process == NULL) {
        xxemul_destroy(successor);
        successor = NULL;
        if (status != NULL) *status = XXEMUL_STATUS_INVALID_IMAGE;
    } else if (status != NULL) {
        *status = XXEMUL_STATUS_OK;
    }
done:
    free(argv);
    free(envp);
    return successor;
#else
    (void)emulator;
    if (status) *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return NULL;
#endif
}

xxemul_arch xxemul_get_arch(const xxemul *emulator)
{
    return emulator == NULL ? UINT32_C(0) : emulator->arch;
}

static uint32_t macho_word(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t macho_qword(const uint8_t *p)
{
    return macho_word(p) | (uint64_t)macho_word(p + 4) << 32;
}

static uint32_t macho_fat_u32(const uint8_t *p, int little)
{
    if (little) return macho_word(p);
    return (uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24;
}

static uint64_t macho_fat_u64(const uint8_t *p, int little)
{
    if (little) return macho_qword(p);
    return (uint64_t)macho_fat_u32(p + 4, 0) | (uint64_t)macho_fat_u32(p, 0) << 32;
}

int xxemul_select_macho_slice(const void *prefix, size_t prefix_size, uint64_t file_size,
                              uint64_t *offset_out, uint64_t *length_out, uint32_t *cpu_out, uint32_t *subtype_out)
{
    return xxemul_select_macho_slice_for(0, prefix, prefix_size, file_size, offset_out, length_out, cpu_out, subtype_out);
}

xxemul_image_format xxemul_macho_cpu_format(uint32_t cpu, uint32_t subtype)
{
    if (XXEMUL_ENABLE_ARM && cpu == 0x0100000cu && (subtype & 0xffffffu) <= 2u)
        return (subtype & 0xffffffu) == 2u ? XXEMUL_IMAGE_MACHO_ARM64E : XXEMUL_IMAGE_MACHO_ARM64;
    if (XXEMUL_ENABLE_X86 && cpu == 0x01000007u) return XXEMUL_IMAGE_MACHO_X64;
    if (XXEMUL_ENABLE_ARM && cpu == 12u) return XXEMUL_IMAGE_MACHO_ARM;
    if (XXEMUL_ENABLE_X86 && cpu == 7u) return XXEMUL_IMAGE_MACHO_I386;
    return 0;
}

int xxemul_select_macho_slice_for(xxemul_image_format requested, const void *prefix, size_t prefix_size, uint64_t file_size,
                              uint64_t *offset_out, uint64_t *length_out, uint32_t *cpu_out, uint32_t *subtype_out)
{
    const uint8_t *image = prefix;
    uint32_t magic, count, i, best_cpu = 0, best_subtype = 0;
    uint64_t best_offset = 0, best_size = 0;
    int little, wide, best_rank = 0;
    size_t record_size;
    if (!XXEMUL_ENABLE_DARWIN) return 0;
    if (!image || prefix_size < 8u || prefix_size > file_size || !offset_out || !length_out || !cpu_out || !subtype_out) return -1;
    magic = macho_fat_u32(image, 0);
    if (magic != UINT32_C(0xcafebabe) && magic != UINT32_C(0xbebafeca) && magic != UINT32_C(0xcafebabf) && magic != UINT32_C(0xbfbafeca)) return -1;
    little = magic == UINT32_C(0xbebafeca) || magic == UINT32_C(0xbfbafeca);
    wide = magic == UINT32_C(0xcafebabf) || magic == UINT32_C(0xbfbafeca);
    record_size = wide ? 32u : 20u;
    count = macho_fat_u32(image + 4, little);
    if (!count || count > (prefix_size - 8u) / record_size) return -1;
    for (i = 0; i < count; ++i) {
        const uint8_t *record = image + 8u + (size_t)i * record_size;
        uint32_t cpu = macho_fat_u32(record, little), subtype = macho_fat_u32(record + 4u, little);
        uint64_t offset = wide ? macho_fat_u64(record + 8u, little) : macho_fat_u32(record + 8u, little);
        uint64_t length = wide ? macho_fat_u64(record + 16u, little) : macho_fat_u32(record + 12u, little);
        uint32_t alignment = macho_fat_u32(record + (wide ? 24u : 16u), little);
        int rank = 0;
        xxemul_image_format candidate = xxemul_macho_cpu_format(cpu, subtype);
        /* CPU format IDs are ordered by automatic selection priority. */
        if (!requested || requested == candidate) rank = (int)candidate;
        if (alignment > 63u || !length || offset < 8u + (uint64_t)count * record_size || (offset & ((UINT64_C(1) << alignment) - 1u)) ||
            offset > file_size || length > file_size - offset || (wide && macho_fat_u32(record + 28u, little)))
            return -1;
        if (rank > best_rank) {
            best_rank = rank;
            best_offset = offset;
            best_size = length;
            best_subtype = subtype;
            best_cpu = cpu;
        }
    }
    if (!best_rank) return 0;
    *offset_out = best_offset;
    *length_out = best_size;
    *cpu_out = best_cpu;
    *subtype_out = best_subtype;
    return best_cpu & 0x01000000u ? 64 : 32;
}

int xxemul_probe_macho_entry(const void *prefix, size_t prefix_size, uint64_t file_size)
{
    const uint8_t *p = (const uint8_t *)prefix;
    if (!XXEMUL_ENABLE_DARWIN || !p || prefix_size < 28) return 0;
    uint32_t magic = macho_word(p), cpu = macho_word(p + 4);
    int wide = magic == UINT32_C(0xfeedfacf);
    int darwin = wide && cpu == 0x0100000cu;
    if (wide ? !darwin && cpu != 0x01000007u : (magic != UINT32_C(0xfeedface) || (cpu != 7 && cpu != 12))) return 0;
    if (macho_word(p + 12) != 2 || (!darwin && (macho_word(p + 24) & 4u))) return 0; /* MH_EXECUTE, no MH_DYLDLINK */
    size_t pos = wide ? 32 : 28;
    uint32_t count = macho_word(p + 16), bytes = macho_word(p + 20);
    if ((!darwin && bytes > 65536) || pos > prefix_size || bytes > prefix_size - pos || pos + bytes > file_size || count > 65535 || count > bytes / 8) return 0;
    size_t end = pos + bytes;
    uint64_t entry = UINT64_MAX;
    int thread = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (end - pos < 8) return 0;
        uint32_t cmd = macho_word(p + pos), len = macho_word(p + pos + 4);
        if (len < 8 || len > end - pos || (len & (wide ? 7u : 3u))) return 0;
        if (cmd == 0x80000028u) {
            if (len != 24 || entry != UINT64_MAX) return 0;
            entry = macho_qword(p + pos + 8);
            if (entry >= file_size) return 0;
        } else if (cmd == 5 && darwin) {
            /* LC_UNIXTHREAD specifies a virtual PC, not an LC_MAIN file offset. */
            if (len != 288 || entry != UINT64_MAX || macho_word(p + pos + 8) != 6 || macho_word(p + pos + 12) != 68) return 0;
            thread = 1;
            entry = macho_qword(p + pos + 272);
            if (entry == UINT64_MAX) return 0;
        } else if (cmd == (wide ? 25u : 1u)) {
            uint32_t base = wide ? 72u : 56u;
            if (len < base) return 0;
            uint32_t sections = macho_word(p + pos + base - 8);
            if (darwin ? (uint64_t)sections * 80 + base != len : (len != base || sections)) return 0;
        } else if (cmd == 1 || cmd == 25 || (!darwin && (cmd != 0x1bu || len != 24))) return 0;
        pos += len;
    }
    if (pos != end || (!thread && entry < end) || entry == UINT64_MAX) return 0;
    int mapped = 0;
    for (pos = wide ? 32 : 28; pos < end; pos += macho_word(p + pos + 4)) {
        const uint8_t *s = p + pos;
        if (macho_word(s) != (wide ? 25u : 1u)) continue;
        uint64_t va = wide ? macho_qword(s + 24) : macho_word(s + 24);
        uint64_t span = wide ? macho_qword(s + 32) : macho_word(s + 28);
        uint64_t off = wide ? macho_qword(s + 40) : macho_word(s + 32);
        uint64_t size = wide ? macho_qword(s + 48) : macho_word(s + 36);
        if (off > file_size || size > file_size - off || size > span || span > UINT64_MAX - va) return 0;
        uint64_t origin = thread ? va : off;
        if (entry >= origin && entry - origin < size && (macho_word(s + (wide ? 60 : 44)) & 4u)) {
            uint64_t delta = entry - origin, pc = va + delta;
            if (cpu == 12 && (pc & 1u)) {
                /* Thumb encodes the mode in bit zero of the entry address. */
                if (!delta || off + delta - 1 < end) return 0;
            } else if ((darwin || cpu == 12) && ((pc & 3u) || size - delta < 4)) return 0;
            ++mapped;
        }
    }
    return mapped == 1;
}

uint32_t xxemul_get_macho_cpu_subtype(const xxemul *emulator)
{
    return emulator ? emulator->macho_cpu_subtype : 0;
}

xxemul_mode xxemul_get_mode(const xxemul *emulator)
{
    return emulator == NULL ? UINT32_C(0) : emulator->mode;
}

uint64_t xxemul_get_region_address(const xxemul *emulator)
{
    return emulator == NULL ? UINT64_C(0) : emulator->region_address;
}

size_t xxemul_get_region_size(const xxemul *emulator)
{
    return emulator == NULL ? 0 : emulator->region_size;
}

static uint64_t xxemul_memory_clock_ns(void)
{
#if defined(_WIN32)
    LARGE_INTEGER ticks, frequency;
    if (!QueryPerformanceCounter(&ticks) || !QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return 0u;
    const uint64_t value = (uint64_t)ticks.QuadPart, rate = (uint64_t)frequency.QuadPart;
    return value / rate * UINT64_C(1000000000) + value % rate * UINT64_C(1000000000) / rate;
#elif defined(CLOCK_MONOTONIC)
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return 0u;
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
#else
    return 0u;
#endif
}

static uint64_t xxemul_memory_elapsed_ns(uint64_t start)
{
    const uint64_t end = xxemul_memory_clock_ns();
    return start && end >= start ? end - start : 0u;
}

/* Windows checks guest permissions before translating a flat offset.
 * Charge one validation per operation, even when both checks run. */
static inline int xxemul_data_check(xxemul *emulator, uint64_t address, size_t size, unsigned access,
                                    size_t *offset, xxemul_memory_metrics *metrics)
{
    const uint64_t start = metrics ? xxemul_memory_clock_ns() : 0u;
    const int valid = XXEMUL_ENABLE_WINDOWS && !offset
        ? xxemul_windows_memory_access(emulator->windows, address, size, access, 1)
        : xxemul_region_contains(emulator, address, size, offset);
    if (metrics) {
        metrics->validation_ns += xxemul_memory_elapsed_ns(start);
        ++metrics->validation_count;
    }
    return valid;
}

static xxemul_status xxemul_read_memory_impl(xxemul *emulator, uint64_t address, void *buffer, size_t size, xxemul_memory_metrics *metrics)
{
    size_t offset;

    if (size == 0) {
        return emulator == NULL ? XXEMUL_STATUS_INVALID_ARGUMENT : XXEMUL_STATUS_OK;
    }
    if (XXEMUL_ENABLE_WINDOWS && emulator && emulator->windows && buffer != NULL &&
        xxemul_windows_kuser_shared_read(emulator->windows, address, buffer, size)) {
        return XXEMUL_STATUS_OK;
    }
    if (XXEMUL_ENABLE_WINDOWS && emulator && buffer && emulator->windows && emulator->in_step && !emulator->x86_fetching) {
        if (!xxemul_data_check(emulator, address, size, 0u, NULL, metrics)) return XXEMUL_STATUS_ADDRESS_FAULT;
        metrics = NULL;
    }
#if XXEMUL_ENABLE_ELF
    if (emulator != NULL && buffer != NULL && emulator->linux_process != NULL) {
        int mapped = xxemul_linux_mapping_read(emulator->linux_process, address, buffer, size);
        if (mapped != 0) return mapped > 0 ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
#endif
    if (buffer == NULL || !xxemul_data_check(emulator, address, size, 0u, &offset, metrics)) {
        if (XXEMUL_ENABLE_WINDOWS && emulator && buffer && emulator->windows && xxemul_windows_sparse_copy(emulator->windows, address, buffer, size, 0))
            return XXEMUL_STATUS_OK;
        if (emulator && emulator->in_step && buffer) {
            emulator->fault_address = address;
            emulator->fault_access = emulator->x86_fetching ? 8u : 0u;
            emulator->fault_address_valid = 1;
        }
        return buffer == NULL ? XXEMUL_STATUS_INVALID_ARGUMENT : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    xxemul_copy_small(buffer, emulator->region_data + offset, size);
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_write_memory_impl(xxemul *emulator, uint64_t address, const void *buffer, size_t size, xxemul_memory_metrics *metrics)
{
    size_t offset;

    if (size == 0) {
        return emulator == NULL ? XXEMUL_STATUS_INVALID_ARGUMENT : XXEMUL_STATUS_OK;
    }
    if (XXEMUL_ENABLE_WINDOWS && emulator && buffer && emulator->windows && emulator->in_step) {
        if (!xxemul_data_check(emulator, address, size, 1u, NULL, metrics)) return XXEMUL_STATUS_ADDRESS_FAULT;
        metrics = NULL;
    }
    /* Host/debugger writes and guest stores conservatively invalidate an
     * outstanding MIPS LL/SC reservation, including writes through mmap. */
    if (emulator != NULL && emulator->arch == XXEMUL_ARCH_MIPS) {
        emulator->mips_reservation_valid = 0;
        emulator->mips64_reservation_valid = 0;
    }
#if XXEMUL_ENABLE_ELF
    if (emulator != NULL && buffer != NULL && emulator->linux_process != NULL) {
        int mapped = xxemul_linux_mapping_write(emulator->linux_process, address, buffer, size);
        if (mapped != 0) return mapped > 0 ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
#endif
    if (buffer == NULL || !xxemul_data_check(emulator, address, size, 1u, &offset, metrics)) {
        if (XXEMUL_ENABLE_WINDOWS && emulator && buffer && emulator->windows && xxemul_windows_sparse_copy(emulator->windows, address, (void *)buffer, size, 1))
            return XXEMUL_STATUS_OK;
        if (emulator && emulator->in_step && buffer) {
            emulator->fault_address = address;
            emulator->fault_access = 1u;
            emulator->fault_address_valid = 1;
        }
        return buffer == NULL ? XXEMUL_STATUS_INVALID_ARGUMENT : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    xxemul_copy_small(emulator->region_data + offset, buffer, size);
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows)
        xxemul_windows_mapping_write(emulator->windows, address, buffer, size);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_read_memory(xxemul *emulator, uint64_t address, void *buffer, size_t size)
{
    xxemul_memory_metrics *metrics = emulator ? emulator->memory_metrics : NULL;
    if (!metrics || !emulator->in_step || emulator->x86_fetching || !size || !buffer)
        return xxemul_read_memory_impl(emulator, address, buffer, size, NULL);
    const uint64_t start = xxemul_memory_clock_ns();
    const xxemul_status status = xxemul_read_memory_impl(emulator, address, buffer, size, metrics);
    metrics->read_ns += xxemul_memory_elapsed_ns(start);
    ++metrics->read_count;
    return status;
}

xxemul_status xxemul_write_memory(xxemul *emulator, uint64_t address, const void *buffer, size_t size)
{
    xxemul_memory_metrics *metrics = emulator ? emulator->memory_metrics : NULL;
    if (!metrics || !emulator->in_step || emulator->x86_fetching || !size || !buffer)
        return xxemul_write_memory_impl(emulator, address, buffer, size, NULL);
    const uint64_t start = xxemul_memory_clock_ns();
    const xxemul_status status = xxemul_write_memory_impl(emulator, address, buffer, size, metrics);
    metrics->write_ns += xxemul_memory_elapsed_ns(start);
    ++metrics->write_count;
    return status;
}

uint64_t xxemul_sign_extend(uint64_t value, uint8_t size)
{
    uint64_t mask;
    uint64_t sign;

    if (size == 0u || size >= 8u) {
        return value;
    }
    mask = xxemul_mask_for_size(size);
    sign = UINT64_C(1) << (size * 8u - 1u);
    value &= mask;
    return (value ^ sign) - sign;
}

xxemul_status xxemul_load_integer(xxemul *emulator, uint64_t address, uint8_t size, uint64_t *value)
{
    uint8_t bytes[8] = {0};
    uint64_t result = UINT64_C(0);
    xxemul_status status;

    if (value == NULL || size == 0u || size > sizeof(bytes)) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    status = xxemul_read_memory(emulator, address, bytes, size);
    if (status != XXEMUL_STATUS_OK) {
        return status;
    }
#if XXEMUL_LITTLE_ENDIAN_HOST
    memcpy(&result, bytes, sizeof(result));
#else
    for (uint8_t index = 0; index < size; ++index) result |= (uint64_t)bytes[index] << (index * 8u);
#endif
    *value = result;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_store_integer(xxemul *emulator, uint64_t address, uint8_t size, uint64_t value)
{
    uint8_t bytes[8];

    if (size == 0u || size > sizeof(bytes)) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
#if XXEMUL_LITTLE_ENDIAN_HOST
    memcpy(bytes, &value, sizeof(bytes));
#else
    for (uint8_t index = 0; index < size; ++index) bytes[index] = (uint8_t)(value >> (index * 8u));
#endif
    return xxemul_write_memory(emulator, address, bytes, size);
}

#if !XXEMUL_ENABLE_X86 && !XXEMUL_ENABLE_WINDOWS
xxemul_status xxemul_get_x86_fxsave(const xxemul *emulator, uint8_t bytes[512])
{
    (void)emulator;
    (void)bytes;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
#endif

void xxemul_machine_profile_default(xxemul_machine_profile *profile)
{
    if (!profile) return;
    profile->video_adapter = XXEMUL_VIDEO_ADAPTER_VGA;
    profile->conventional_kib = 640u;
    profile->extended_kib = 15360u; /* 15 MiB above 1 MiB. */
    profile->fixed_disk_count = 1u;
    profile->fixed_disk_mib = 504u; /* The classic CHS limit; plenty for installers. */
}

xxemul_status xxemul_set_machine_profile(xxemul *emulator, const xxemul_machine_profile *profile)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (profile) {
        if (profile->video_adapter > XXEMUL_VIDEO_ADAPTER_VGA) return XXEMUL_STATUS_INVALID_ARGUMENT;
        emulator->machine_profile = *profile;
    } else {
        xxemul_machine_profile_default(&emulator->machine_profile);
    }
    /* Refresh the BIOS data area hard-disk count for a machine already in DOS mode. */
#if XXEMUL_ENABLE_MSDOS
    if (emulator->dos_mode && emulator->region_size > 0x48au) {
        emulator->region_data[0x475u] = emulator->machine_profile.fixed_disk_count;
        xxemul_dos_store_video_switches(emulator);
    }
#endif
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_machine_profile(const xxemul *emulator, xxemul_machine_profile *profile)
{
    if (!emulator || !profile) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *profile = emulator->machine_profile;
    return XXEMUL_STATUS_OK;
}

/* BIOS timer-tick count (BDA 40:6C), the guest's elapsed-time counter. */
#define XXEMUL_TICKS_PER_DAY 0x1800b0u /* 1,573,040 ticks of ~54.925 ms (18.2065 Hz). */

static uint32_t xxemul_clock_ticks(const xxemul *emulator)
{
    if (!emulator->region_data || emulator->region_size <= 0x46fu) return 0u;
    const uint8_t *p = emulator->region_data + 0x46cu;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

int64_t xxemul_guest_unixtime(const xxemul *emulator)
{
    if (!emulator || emulator->clock_mode == XXEMUL_CLOCK_HOST) return (int64_t)time(NULL);
    if (emulator->clock_mode == XXEMUL_CLOCK_FROZEN) return emulator->clock_epoch;
    /* VIRTUAL: advance from the epoch by the guest's own timer ticks. */
    return emulator->clock_epoch +
        (int64_t)((uint64_t)xxemul_clock_ticks(emulator) * 86400u / XXEMUL_TICKS_PER_DAY);
}

xxemul_status xxemul_set_clock(xxemul *emulator, int64_t epoch_unix, xxemul_clock_mode mode)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (mode != XXEMUL_CLOCK_HOST && mode != XXEMUL_CLOCK_VIRTUAL && mode != XXEMUL_CLOCK_FROZEN)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->clock_mode = (uint8_t)mode;
    if (mode == XXEMUL_CLOCK_VIRTUAL) {
        /* epoch_unix is the guest time now, so anchor tick 0 before the ticks already run. */
        emulator->clock_epoch = epoch_unix -
            (int64_t)((uint64_t)xxemul_clock_ticks(emulator) * 86400u / XXEMUL_TICKS_PER_DAY);
    } else {
        emulator->clock_epoch = epoch_unix;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_clock(const xxemul *emulator, int64_t *epoch_unix, xxemul_clock_mode *mode)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (epoch_unix) *epoch_unix = xxemul_guest_unixtime(emulator);
    if (mode) *mode = (xxemul_clock_mode)emulator->clock_mode;
    return XXEMUL_STATUS_OK;
}

void xxemul_volume_default(xxemul_volume *volume)
{
    if (!volume) return;
    memset(volume, 0, sizeof(*volume));
    volume->serial = 0x1d3c5a7eu; /* A stable, arbitrary serial. */
    memcpy(volume->label, "XXEMUL", 7);
    memcpy(volume->filesystem, "FAT16", 6);
    volume->total_bytes = 0u; /* Report the real mounted capacity by default. */
    volume->free_bytes = 0u;
}

xxemul_status xxemul_set_volume(xxemul *emulator, const xxemul_volume *volume)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (volume) {
        emulator->volume = *volume;
        /* Keep the strings NUL-terminated whatever the caller passed. */
        emulator->volume.label[sizeof(emulator->volume.label) - 1u] = '\0';
        emulator->volume.filesystem[sizeof(emulator->volume.filesystem) - 1u] = '\0';
    } else {
        xxemul_volume_default(&emulator->volume);
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_volume(const xxemul *emulator, xxemul_volume *volume)
{
    if (!emulator || !volume) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *volume = emulator->volume;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_ports(xxemul *emulator, unsigned serial_count, unsigned parallel_count)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (serial_count > 4u || parallel_count > 3u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->serial_ports = (uint8_t)serial_count;
    emulator->parallel_ports = (uint8_t)parallel_count;
    /* Refresh the BIOS data-area equipment word for a machine already in DOS mode. */
    if (emulator->dos_mode && emulator->region_size > 0x411u) {
        uint16_t equipment = xxemul_equipment_word(emulator);
        emulator->region_data[0x410u] = (uint8_t)equipment;
        emulator->region_data[0x411u] = (uint8_t)(equipment >> 8u);
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_ports(const xxemul *emulator, unsigned *serial_count, unsigned *parallel_count)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (serial_count) *serial_count = emulator->serial_ports;
    if (parallel_count) *parallel_count = emulator->parallel_ports;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_port_echo(xxemul *emulator, int serial_to_stdout, int parallel_to_stdout)
{
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->echo_serial = serial_to_stdout ? 1u : 0u;
    emulator->echo_parallel = parallel_to_stdout ? 1u : 0u;
    return XXEMUL_STATUS_OK;
}

unsigned xxemul_serial_input(xxemul *emulator, unsigned port, const void *bytes, size_t count)
{
    const uint8_t *data = (const uint8_t *)bytes;
    unsigned stored = 0u;
    size_t i;
    if (!emulator || !bytes || port >= 4u || port >= emulator->serial_ports) return 0u;
    for (i = 0u; i < count; ++i) {
        xxemul_dos_uart *uart = &emulator->uart[port];
        if (uart->rx_count >= XXEMUL_DOS_UART_RX) break;
        uart->rx[(uart->rx_head + uart->rx_count) % XXEMUL_DOS_UART_RX] = data[i];
        ++uart->rx_count;
        ++stored;
    }
    return stored;
}

void xxemul_serial_line_status(xxemul *emulator, unsigned port, unsigned flags)
{
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return;
    emulator->uart[port].lsr_errors |= (uint8_t)(flags & 0x1Eu);
}

size_t xxemul_serial_read(xxemul *emulator, unsigned port, void *bytes, size_t max)
{
    uint8_t *out = (uint8_t *)bytes;
    xxemul_dos_uart *uart;
    size_t taken = 0u;
    if (!emulator || !bytes || port >= 4u || port >= emulator->serial_ports) return 0u;
    uart = &emulator->uart[port];
    while (taken < max && uart->rx_count) {
        out[taken++] = uart->rx[uart->rx_head];
        uart->rx_head = (uint8_t)((uart->rx_head + 1u) % XXEMUL_DOS_UART_RX);
        --uart->rx_count;
    }
    return taken;
}

unsigned xxemul_serial_rx_count(const xxemul *emulator, unsigned port)
{
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return 0u;
    return emulator->uart[port].rx_count;
}

unsigned xxemul_serial_line_errors(const xxemul *emulator, unsigned port)
{
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return 0u;
    return emulator->uart[port].lsr_errors & 0x1Eu;
}

unsigned xxemul_serial_take_line_errors(xxemul *emulator, unsigned port)
{
    unsigned errors;
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return 0u;
    errors = emulator->uart[port].lsr_errors & 0x1Eu;
    emulator->uart[port].lsr_errors = 0u;
    return errors;
}

unsigned xxemul_serial_modem_status(const xxemul *emulator, unsigned port)
{
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return 0u;
    return emulator->uart[port].msr;
}

unsigned xxemul_serial_modem_output(const xxemul *emulator, unsigned port)
{
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return 0u;
    return emulator->uart[port].mcr & 0x0Fu;
}

unsigned xxemul_serial_baud(const xxemul *emulator, unsigned port)
{
    unsigned divisor;
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return 0u;
    divisor = (unsigned)emulator->uart[port].dll | ((unsigned)emulator->uart[port].dlm << 8u);
    return divisor ? (115200u / divisor) : 0u;
}

void xxemul_serial_modem_input(xxemul *emulator, unsigned port, unsigned levels)
{
    xxemul_dos_uart *uart;
    uint8_t new_levels, delta;
    if (!emulator || port >= 4u || port >= emulator->serial_ports) return;
    uart = &emulator->uart[port];
    new_levels = (uint8_t)(levels & 0xF0u);
    /* Each changed input line latches its delta bit (DCTS/DDSR/TERI/DDCD). */
    delta = (uint8_t)((new_levels ^ (uart->msr & 0xF0u)) >> 4u);
    uart->msr = (uint8_t)(new_levels | ((uart->msr | delta) & 0x0Fu));
    uart->msr_valid = 1u;
}

void xxemul_serial_transmit(xxemul *emulator, unsigned port, const void *bytes, size_t count)
{
    const uint8_t *data = (const uint8_t *)bytes;
    size_t i;
    if (!emulator || !bytes || port >= 4u || port >= emulator->serial_ports) return;
    if (!emulator->echo_serial) return;
    for (i = 0u; i < count; ++i) xxemul_emit_output(emulator, 1, &data[i], 1u);
}

uint16_t xxemul_equipment_word(const xxemul *emulator)
{
    /* Base: floppy present, 80x25 colour. Bits 9-11 = serial ports, 14-15 = parallel. */
    unsigned serial = emulator->serial_ports > 7u ? 7u : emulator->serial_ports;
    unsigned parallel = emulator->parallel_ports > 3u ? 3u : emulator->parallel_ports;
    /* Bit 1: a math coprocessor is installed. */
    return (uint16_t)(0x0021u | (emulator->dos_no_8087 ? 0u : 2u) | (serial << 9u) | (parallel << 14u));
}

xxemul_status xxemul_get_x86_state(const xxemul *emulator, xxemul_x86_state *state)
{
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_X86) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    *state = emulator->x86;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_x86_state(xxemul *emulator, const xxemul_x86_state *state)
{
    unsigned index;
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_X86) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    /* A real-mode debugger selector write must reload its segment base,
     * just as a guest MOV/POP to that segment would. Keep unchanged hidden
     * caches, including unreal-mode limits, and leave protected descriptors
     * under their existing instruction/DPMI handling. */
    if (XXEMUL_ENABLE_MSDOS && emulator->dos_mode && emulator->mode == XXEMUL_MODE_X86_16 && !(emulator->dos_cr0 & 1u)) {
        for (index = 0; index < XXEMUL_X86_SEGMENT_COUNT; ++index)
            if (emulator->x86.segment[index] != state->segment[index]) emulator->dos_segments[index].valid = 0;
    }
    emulator->x86 = *state;
    emulator->x86.flags |= UINT64_C(2);
    emulator->halted = 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_x86_undocumented_opcodes(xxemul *emulator, int enabled)
{
#if XXEMUL_ENABLE_X86
    if (emulator == NULL || emulator->arch != XXEMUL_ARCH_X86) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (enabled) {
        cdisasm_x86_decode_flags available;
        if (cdisasm_x86_cpu_decode_flag_mask(emulator->cpu_id, emulator->mode, &available) != CDISASM_STATUS_OK ||
            !cdisasm_decode_flags_test_bit(&available, CDISASM_X86_DECODE_BIT_UNDOCUMENTED)) {
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        cdisasm_decode_flags_set_bit(&emulator->decode_flags, CDISASM_X86_DECODE_BIT_UNDOCUMENTED);
    } else {
        cdisasm_decode_flags_clear_bit(&emulator->decode_flags, CDISASM_X86_DECODE_BIT_UNDOCUMENTED);
    }
    /* Cached instructions were decoded with the old flags (see also xxemul_set_cpu). */
    xx_mem_free(emulator->x86_decode_cache);
    emulator->x86_decode_cache = NULL;
    return XXEMUL_STATUS_OK;
#else
    (void)emulator;
    (void)enabled;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_get_arm_state(const xxemul *emulator, xxemul_arm_state *state)
{
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_ARM) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    *state = emulator->arm;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_arm_state(xxemul *emulator, const xxemul_arm_state *state)
{
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_ARM) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    emulator->arm = *state;
    emulator->halted = 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_mips_state(const xxemul *emulator, xxemul_mips_state *state)
{
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_MIPS || (emulator->mode != XXEMUL_MODE_MIPS32 && emulator->mode != XXEMUL_MODE_MIPS32_BE))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = emulator->mips;
    state->gpr[0] = 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_mips_state(xxemul *emulator, const xxemul_mips_state *state)
{
#if XXEMUL_ENABLE_MIPS
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_MIPS || (emulator->mode != XXEMUL_MODE_MIPS32 && emulator->mode != XXEMUL_MODE_MIPS32_BE) ||
        (state->pc & (xxemul_mips_nano_profile(emulator) ? 1u : 3u)))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->mips.pc != state->pc) emulator->mips_delay_pending = 0;
    emulator->mips = *state;
    emulator->mips.gpr[0] = 0;
    emulator->mips_reservation_valid = 0;
    emulator->halted = 0;
    return XXEMUL_STATUS_OK;
#else
    (void)emulator;
    (void)state;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_get_mips64_state(const xxemul *emulator, xxemul_mips64_state *state)
{
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_MIPS || (emulator->mode != XXEMUL_MODE_MIPS64 && emulator->mode != XXEMUL_MODE_MIPS64_BE))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = emulator->mips64;
    state->gpr[0] = 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_mips64_state(xxemul *emulator, const xxemul_mips64_state *state)
{
    if (emulator == NULL || state == NULL || emulator->arch != XXEMUL_ARCH_MIPS || (emulator->mode != XXEMUL_MODE_MIPS64 && emulator->mode != XXEMUL_MODE_MIPS64_BE) ||
        (state->pc & 3u))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->mips64.pc != state->pc) emulator->mips64_delay_pending = 0;
    emulator->mips64 = *state;
    emulator->mips64.gpr[0] = 0;
    emulator->mips64_reservation_valid = 0;
    emulator->halted = 0;
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_step_inner(xxemul *emulator, xxemul_step_info *info, uint64_t limit, uint64_t *retired);
#if XXEMUL_ENABLE_WINDOWS && XXEMUL_ENABLE_X86
uint64_t xxemul_x86_run_fast_accounted(xxemul *emulator, uint64_t limit);
#endif

void xxemul_step_trace_init(xxemul *emulator)
{
    if (emulator->step_trace == 0)
        emulator->step_trace = getenv("XXEMUL_STEP_TRACE") != NULL ? 1 : -1;
}

static void xxemul_step_ring_record(xxemul *emulator)
{
    size_t offset;
    unsigned index;
    xxemul_step_trace_init(emulator);
    if (emulator->step_trace < 0 || emulator->arch != XXEMUL_ARCH_X86) return;
    index = emulator->step_ring_pos++ % 64u;
    emulator->step_ring[index].ip = emulator->x86.ip;
    emulator->step_ring[index].sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    memset(emulator->step_ring[index].bytes, 0, sizeof(emulator->step_ring[index].bytes));
    if (emulator->x86.ip >= emulator->region_address && emulator->x86.ip - emulator->region_address + 8u <= emulator->region_size) {
        offset = (size_t)(emulator->x86.ip - emulator->region_address);
        memcpy(emulator->step_ring[index].bytes, emulator->region_data + offset, 8u);
    }
}

static void xxemul_step_ring_dump(xxemul *emulator)
{
    unsigned have, age, printed;
    if (emulator == NULL || emulator->step_trace <= 0) return;
    have = emulator->step_ring_pos < 64u ? emulator->step_ring_pos : 64u;
    if (have == 0u) return;
    printed = have < 48u ? have : 48u;
    fprintf(stderr, "[xxemul step trace] last %u instructions:\n", printed);
    for (age = printed; age > 0u; --age) {
        unsigned slot = (emulator->step_ring_pos + 64u - age) % 64u;
        const uint8_t *b = emulator->step_ring[slot].bytes;
        fprintf(stderr, "[step] ip=%08llx sp=%08llx %02x %02x %02x %02x %02x %02x %02x %02x\n",
                (unsigned long long)emulator->step_ring[slot].ip,
                (unsigned long long)emulator->step_ring[slot].sp,
                b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    }
    fflush(stderr);
}

void xxemul_dump_step_history(xxemul *emulator)
{
    xxemul_step_ring_dump(emulator);
}

static xxemul_status xxemul_step_impl(xxemul *emulator, xxemul_step_info *info, uint64_t limit, uint64_t *retired)
{
    xxemul_status status;

    if (emulator == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    xxemul_step_ring_record(emulator);
    emulator->windows_native_policy_locked = 1u;
    emulator->in_step = 1;
    int hlt_waiting = XXEMUL_ENABLE_MSDOS && emulator->dos_hlt_waiting && !emulator->halted;
    if (hlt_waiting) {
        if (info != NULL) {
            xx_mem_zero(info, sizeof(*info));
            (void)xxemul_get_current_address(emulator, &info->address);
            info->next_address = info->address;
        }
        status = XXEMUL_STATUS_OK;
    } else {
        status = xxemul_step_inner(emulator, info, limit, retired);
#if XXEMUL_ENABLE_ELF
        if (status == XXEMUL_STATUS_ADDRESS_FAULT && emulator->linux_process != NULL && xxemul_linux_memory_fault(emulator->linux_process))
            status = XXEMUL_STATUS_OK;
#endif
    }
    /* The history is recorded only when XXEMUL_STEP_TRACE is set. Dump it on
     * the instruction limit too: a stub that spins without APIs is otherwise
     * invisible (Upack 0.399 post-transfer loop). */
    if (status != XXEMUL_STATUS_OK && status != XXEMUL_STATUS_INPUT_REQUIRED)
        xxemul_step_ring_dump(emulator);
#if XXEMUL_ENABLE_ELF
    status = xxemul_elf_primary_after_step(emulator, status);
#endif
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows != NULL && status == XXEMUL_STATUS_HALTED)
        status = xxemul_windows_after_exit(emulator->windows);
    emulator->x86_fetching = 0;
#if XXEMUL_ENABLE_MSDOS
    if (status == XXEMUL_STATUS_OK && emulator->dos_mode && !emulator->win16) {
        if (emulator->audio || emulator->pc_speaker.reload) xxemul_dos_audio_step(emulator);
        xxemul_bios_advance_clock(emulator);
        /* The dispatcher owns shared interrupt eligibility. Protected DPMI
         * clients use its bounded default-BIOS virtual timer service. */
        int wake = hlt_waiting && xxemul_x86_dos_irq_ready(emulator), entered = 0;
        status = xxemul_x86_dos_dispatch_irqs(emulator, info, 1, &entered);
        if (hlt_waiting && (wake || entered)) emulator->dos_hlt_waiting = 0u;
    } else if (status == XXEMUL_STATUS_INPUT_REQUIRED && emulator->dos_mode && !emulator->win16 && emulator->dos_irq1_pending) {
        /* A BIOS/DOS input call can block at its opcode while a guest INT09
         * hook is responsible for making the pending key visible to it. */
        int entered = 0;
        xxemul_status interrupt_status = xxemul_x86_dos_dispatch_irqs(emulator, info, 0, &entered);
        if (entered || interrupt_status != XXEMUL_STATUS_OK) status = interrupt_status;
    }
#endif
    emulator->in_step = 0;
    return status;
}

xxemul_status xxemul_step(xxemul *emulator, xxemul_step_info *info)
{
    return xxemul_step_impl(emulator, info, 0u, NULL);
}

static int xxemul_windows_fault_status(xxemul_status status)
{
    return status == XXEMUL_STATUS_ADDRESS_FAULT || status == XXEMUL_STATUS_BREAKPOINT || status == XXEMUL_STATUS_DECODE_ERROR ||
           status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

#if XXEMUL_ENABLE_X86 && XXEMUL_ENABLE_WINDOWS
/* Guest hardware execution breakpoints (DR0..DR3 + DR7). Guest debug
 * registers are otherwise only visible through CONTEXT; protectors that
 * arm DR0 via an SEH context (Obsidium 1.x) depend on the CPU raising
 * STATUS_SINGLE_STEP before the instruction at DRx executes. */
static int xxemul_windows_x86_debug_break(xxemul *emulator, uint64_t ip)
{
    uint64_t dr7 = emulator->x86_debug[5];
    uint64_t address_mask = emulator->mode == XXEMUL_MODE_X86_64 ? UINT64_MAX : UINT32_MAX;
    uint32_t hit = 0u;
    unsigned i;
    if (emulator->arch != XXEMUL_ARCH_X86 || emulator->windows == NULL || (dr7 & 0xffu) == 0u) return 0;
    ip &= address_mask;
    for (i = 0u; i < 4u; ++i) {
        uint64_t control = (dr7 >> (16u + i * 4u)) & 0xfu;
        uint64_t address = emulator->x86_debug[i] & address_mask;
        if ((dr7 & (UINT64_C(3) << (i * 2u))) != 0u && (control & 3u) == 0u && ((control >> 2u) & 3u) == 0u && address == ip)
            hit |= UINT32_C(1) << i;
    }
    if (hit == 0u) return 0;
    emulator->x86_debug[4] |= hit;
    emulator->windows_exception_code = XXEMUL_WINDOWS_SINGLE_STEP_FAULT;
    return 1;
}
#endif

static xxemul_status xxemul_step_inner(xxemul *emulator, xxemul_step_info *info, uint64_t limit, uint64_t *retired)
{
    xxemul_status status;
    xxemul_x86_state api_before;
    xxemul_arm_state api_before_arm;
    int quiet = 0; /* the Windows layer has nothing to do before this x86 instruction */
    (void)limit;
    (void)retired;
    if (emulator == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    emulator->x86_rep_partial = 0;
    if (info != NULL) *info = (xxemul_step_info){0};
    if (emulator->halted) {
        return XXEMUL_STATUS_HALTED;
    }
#if XXEMUL_ENABLE_ELF
    /* Service synthetic ELF returns before architecture-specific fast paths. */
    if (emulator->elf_primary != NULL && xxemul_elf_primary_try_step(emulator, info, &status)) return status;
#endif
    switch (emulator->arch) {
#if XXEMUL_ENABLE_IA64
        case XXEMUL_ARCH_IA64:
#if XXEMUL_ENABLE_WINDOWS
            if (emulator->windows && xxemul_windows_ia64_try_step(emulator->windows, info, &status)) return status;
#endif
            return xxemul_ia64_step(emulator, info);
#endif
#if XXEMUL_ENABLE_PPC
        case XXEMUL_ARCH_PPC: return xxemul_ppc_step(emulator, info);
#endif
#if XXEMUL_ENABLE_SPU
        case XXEMUL_ARCH_SPU: return xxemul_spu_step(emulator, info);
#endif
#if XXEMUL_ENABLE_RISCV
        case XXEMUL_ARCH_RISCV: return xxemul_riscv_step(emulator, info);
#endif
#if XXEMUL_ENABLE_SPARC
        case XXEMUL_ARCH_SPARC: return xxemul_sparc_step(emulator, info);
#endif
#if XXEMUL_ENABLE_MOS65XX
        case XXEMUL_ARCH_MOS65XX: return xxemul_mos65xx_step(emulator, info);
#endif
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80: return xxemul_z80_step(emulator, info);
#endif
#if XXEMUL_ENABLE_M680X
        case XXEMUL_ARCH_M680X: return xxemul_m680x_step(emulator, info);
#endif
    }
#if XXEMUL_ENABLE_WIN16
    if (emulator->win16 && xxemul_win16_try_step(emulator->win16, &status)) {
        if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
        return status;
    }
#endif
#if XXEMUL_ENABLE_OS2
    if (emulator->os2 != NULL && xxemul_os2_try_step(emulator->os2, info, &status)) {
        if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
        return status;
    }
#endif
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows) {
        if (emulator->arch == XXEMUL_ARCH_X86) api_before = emulator->x86;
        else api_before_arm = emulator->arm;
        emulator->fault_address_valid = 0;
        emulator->windows_exception_code = 0;
        if (!xxemul_windows_memory_access(emulator->windows, emulator->arch == XXEMUL_ARCH_X86 ? emulator->x86.ip : emulator->arm.pc,
                                          emulator->arch == XXEMUL_ARCH_X86 ? 1u : (emulator->mode == XXEMUL_MODE_ARM_T32 ? 2u : 4u), 8u, 1) &&
            !xxemul_windows_is_api_thunk(emulator->windows, emulator->arch == XXEMUL_ARCH_X86 ? emulator->x86.ip : emulator->arm.pc) &&
            !xxemul_windows_is_runtime_sentinel(emulator->windows, emulator->arch == XXEMUL_ARCH_X86 ? emulator->x86.ip : emulator->arm.pc)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            if (emulator->windows_fault_dispatch && emulator->arch == XXEMUL_ARCH_X86 && xxemul_windows_try_exception(emulator->windows, &api_before, status, info))
                return XXEMUL_STATUS_OK;
            if (emulator->windows_fault_dispatch && emulator->arch == XXEMUL_ARCH_ARM &&
                xxemul_windows_try_arm_exception(emulator->windows, &api_before_arm, status, info))
                return XXEMUL_STATUS_OK;
            return status;
        }
    }
#if XXEMUL_ENABLE_X86 && XXEMUL_ENABLE_WINDOWS
    if (emulator->arch == XXEMUL_ARCH_X86 && emulator->windows != NULL && emulator->windows_fault_dispatch &&
        xxemul_windows_x86_debug_break(emulator, emulator->x86.ip)) {
        if (xxemul_windows_try_exception(emulator->windows, &api_before, XXEMUL_WINDOWS_SINGLE_STEP_FAULT, info)) return XXEMUL_STATUS_OK;
        emulator->windows_exception_code = 0u;
    }
#endif
#if XXEMUL_ENABLE_X86 && XXEMUL_ENABLE_WINDOWS
    quiet = emulator->windows != NULL && emulator->arch == XXEMUL_ARCH_X86 && !(emulator->x86_debug[5] & 0xffu) &&
            xxemul_windows_step_quiet(emulator->windows);
#endif
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows != NULL && !quiet && xxemul_windows_try_step(emulator->windows, info, &status)) {
        if (emulator->windows_fault_dispatch && xxemul_windows_fault_status(status) && emulator->arch == XXEMUL_ARCH_X86 &&
            xxemul_windows_try_exception(emulator->windows, &api_before, status, info))
            return XXEMUL_STATUS_OK;
        if (emulator->windows_fault_dispatch && xxemul_windows_fault_status(status) && emulator->arch == XXEMUL_ARCH_ARM &&
            xxemul_windows_try_arm_exception(emulator->windows, &api_before_arm, status, info))
            return XXEMUL_STATUS_OK;
        if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
        /* A front end runs on after LIMIT_REACHED. A Windows function that
         * refused a size without advancing would be called again forever. */
        if (status == XXEMUL_STATUS_LIMIT_REACHED && !emulator->windows_managed_limit &&
            (emulator->arch == XXEMUL_ARCH_ARM ? emulator->arm.pc == api_before_arm.pc :
                                                 emulator->arch == XXEMUL_ARCH_X86 && emulator->x86.ip == api_before.ip))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return status;
    }
#if XXEMUL_ENABLE_X86
#if XXEMUL_ENABLE_DARWIN
    if (emulator->arch == XXEMUL_ARCH_X86 && emulator->darwin != NULL && xxemul_darwin_try_step(emulator->darwin, info, &status)) {
        if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
        return status;
    }
#endif
    if (emulator->arch == XXEMUL_ARCH_X86) {
#if XXEMUL_ENABLE_WINDOWS
        /* Periodic Windows service counted the first instruction already.
         * Keep its successors in the same fast run. */
        if (retired != NULL && emulator->windows != NULL && !quiet) {
            *retired = xxemul_x86_run_fast_accounted(emulator, limit);
            if (*retired != 0u) return XXEMUL_STATUS_OK;
        }
#endif
#if XXEMUL_ENABLE_MSDOS
        uint64_t fault_ip;
#endif
        xxemul_x86_state before;
#if XXEMUL_ENABLE_MSDOS
        xxemul_x86_segment_cache before_segments[6];
        xxemul_mode before_mode = emulator->mode;
#endif
        /* Only a DPMI client with a #GP/#NP/#SS handler needs the instruction rolled back. */
        int segment_faults = XXEMUL_ENABLE_MSDOS && emulator->dos_mode && (emulator->dos_cr0 & 1u) && (emulator->dos_dpmi_exception_set & UINT32_C(0x3800));
#if XXEMUL_ENABLE_MSDOS
        fault_ip = emulator->x86.ip;
#endif
        const xxemul_x86_state *restart = quiet ? &api_before : &before;
        if ((XXEMUL_ENABLE_WINDOWS && emulator->windows && !quiet) || segment_faults) before = emulator->x86;
#if XXEMUL_ENABLE_MSDOS
        if (segment_faults) memcpy(before_segments, emulator->dos_segments, sizeof(before_segments));
#endif
        emulator->fault_address_valid = 0;
        emulator->windows_exception_code = 0;
        emulator->dos_pending_segment_fault = 0u;
        status = xxemul_x86_step(emulator, info);
#if XXEMUL_ENABLE_MSDOS
        if (status == XXEMUL_STATUS_ADDRESS_FAULT && segment_faults && emulator->dos_pending_page_fault_error == UINT32_MAX &&
            xxemul_dpmi_wants_exception(emulator, emulator->dos_pending_segment_fault)) {
            uint32_t fault = emulator->dos_pending_segment_fault;
            /* A fault restarts the instruction: undo its register and segment changes. */
            if (!emulator->x86_rep_partial) emulator->x86 = before;
            memcpy(emulator->dos_segments, before_segments, sizeof(before_segments));
            emulator->mode = before_mode;
            emulator->dos_pending_segment_fault = 0u;
            return xxemul_dpmi_dispatch_exception(emulator, fault, info);
        }
        if (status == XXEMUL_STATUS_ADDRESS_FAULT && emulator->dos_mode && !emulator->win16) {
            return xxemul_x86_dispatch_pending_page_fault(emulator, info, fault_ip);
        }
#endif
        if (XXEMUL_ENABLE_WINDOWS && emulator->windows && emulator->windows_fault_dispatch &&
            xxemul_windows_fault_status(status) &&
            xxemul_windows_try_exception(emulator->windows, restart, status, info))
            return XXEMUL_STATUS_OK;
        if (XXEMUL_ENABLE_WINDOWS && emulator->windows && emulator->windows_fault_dispatch && status == XXEMUL_STATUS_OK && (restart->flags & 0x100u)) {
            /* #DB clears TF before dispatching the single-step exception, so
             * the context and the continued instruction stream must not keep
             * TF set (otherwise every subsequent instruction traps again). */
            emulator->x86.flags &= ~UINT64_C(0x100);
            emulator->x86_debug[4] |= UINT64_C(0x4000);
            if (xxemul_windows_try_exception(emulator->windows, &emulator->x86, XXEMUL_WINDOWS_SINGLE_STEP_FAULT, info)) return XXEMUL_STATUS_OK;
        }
        return status;
    }
#endif
#if XXEMUL_ENABLE_M68K
    if (emulator->arch == XXEMUL_ARCH_M68K) {
#if XXEMUL_ENABLE_ATARIST
        if (emulator->atari) return xxemul_atari_step(emulator, info);
#endif
        status = xxemul_m68k_step(emulator, info);
#if XXEMUL_ENABLE_AMIGAOS
        return xxemul_amigaos_after_step(emulator->amigaos, status);
#else
        return status;
#endif
    }
#endif
#if XXEMUL_ENABLE_MIPS
    if (emulator->arch == XXEMUL_ARCH_MIPS)
        return emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ? xxemul_mips64_step(emulator, info) : xxemul_mips_step(emulator, info);
#endif
#if XXEMUL_ENABLE_DARWIN
    if (emulator->darwin != NULL && xxemul_darwin_try_step(emulator->darwin, info, &status)) {
        if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
        return status;
    }
#endif
#if XXEMUL_ENABLE_ARM
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows && emulator->arch == XXEMUL_ARCH_ARM) {
        xxemul_arm_state before = emulator->arm;
        emulator->fault_address_valid = 0;
        emulator->windows_exception_code = 0;
        status = xxemul_arm_step(emulator, info);
        if (emulator->windows_fault_dispatch && xxemul_windows_fault_status(status)) {
            /* BKPT/BRK leave PC past the instruction, but a Windows ARM
             * breakpoint context reports PC at the trapping instruction. */
            uint64_t after_pc = emulator->arm.pc;
            if (status == XXEMUL_STATUS_BREAKPOINT) emulator->arm.pc = before.pc;
            if (xxemul_windows_try_arm_exception(emulator->windows, &before, status, info)) return XXEMUL_STATUS_OK;
            if (status == XXEMUL_STATUS_BREAKPOINT && emulator->arm.pc == before.pc) emulator->arm.pc = after_pc;
        }
        return status;
    }
    return xxemul_arm_step(emulator, info);
#else
    return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_run(xxemul *emulator, uint64_t instruction_limit, uint64_t *instructions_executed)
{
#if XXEMUL_ENABLE_ELF
    if (emulator != NULL && instruction_limit != 0 && xxemul_linux_in_family(emulator->linux_process))
        return xxemul_linux_run_family(emulator, instruction_limit, instructions_executed);
#endif
    return xxemul_run_alone(emulator, instruction_limit, instructions_executed);
}

/* One machine; a NetBSD or OpenBSD program may have several. */
xxemul_status xxemul_run_alone(xxemul *emulator, uint64_t instruction_limit, uint64_t *instructions_executed)
{
    uint64_t executed = UINT64_C(0);
    xxemul_step_info info;
    xxemul_status status;

    if (emulator == NULL || instruction_limit == 0) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
#if XXEMUL_ENABLE_ELF
    if (emulator->linux_process) xxemul_linux_tick(emulator->linux_process);
#endif
    while (executed < instruction_limit) {
#if XXEMUL_ENABLE_M68K
        if (emulator->arch == XXEMUL_ARCH_M68K) {
            executed += xxemul_m68k_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_Z80
        if (emulator->arch == XXEMUL_ARCH_Z80) {
            executed += xxemul_z80_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if (XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16) && XXEMUL_ENABLE_X86
        if (emulator->dos_mode && emulator->arch == XXEMUL_ARCH_X86) {
            executed += xxemul_x86_run_fast_dos(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if (XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF) && XXEMUL_ENABLE_X86
        if ((emulator->windows || emulator->linux_process) && emulator->arch == XXEMUL_ARCH_X86) {
            executed += xxemul_x86_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
#if XXEMUL_ENABLE_WINDOWS
            /* A compare return is one retired step. Resume the interpreter
             * here so it can spend the remaining budget on the next call. */
            if (emulator->windows && xxemul_windows_try_crt_return(emulator->windows, &status)) {
                if (emulator->windows_fault_dispatch && xxemul_windows_fault_status(status)) {
                    /* The compare continuations change registers only on success. */
                    xxemul_x86_state before = emulator->x86;
                    info = (xxemul_step_info){0};
                    if (xxemul_windows_try_exception(emulator->windows, &before, status, &info)) status = XXEMUL_STATUS_OK;
                }
                emulator->x86_fetching = 0u;
                emulator->in_step = 0u;
                if (status == XXEMUL_STATUS_OK) {
                    ++executed;
                    continue;
                }
                if (instructions_executed != NULL) *instructions_executed = executed;
                return status;
            }
#endif
        }
#endif
#if (XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN) && XXEMUL_ENABLE_ARM
        if ((emulator->windows || emulator->linux_process || emulator->darwin || emulator->arm_flat) && emulator->arch == XXEMUL_ARCH_ARM) {
            executed += xxemul_arm64_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_X86 && (XXEMUL_ENABLE_OS2 || XXEMUL_ENABLE_DARWIN)
        if (emulator->arch == XXEMUL_ARCH_X86 && (emulator->os2 || emulator->darwin)) {
            executed += xxemul_x86_run_fast_native(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_ELF && XXEMUL_ENABLE_MIPS
        if (emulator->linux_process && emulator->arch == XXEMUL_ARCH_MIPS) {
            const int wide = emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE;
            executed += wide ? xxemul_mips64_run_fast(emulator, instruction_limit - executed)
                             : xxemul_mips_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_ELF && XXEMUL_ENABLE_PPC
        if (emulator->linux_process && emulator->arch == XXEMUL_ARCH_PPC) {
            executed += xxemul_ppc_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_ELF && XXEMUL_ENABLE_RISCV
        if (emulator->linux_process && emulator->arch == XXEMUL_ARCH_RISCV) {
            executed += xxemul_riscv_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_SPARC
        if (emulator->arch == XXEMUL_ARCH_SPARC) {
            executed += xxemul_sparc_run_fast(emulator, instruction_limit - executed);
            if (executed >= instruction_limit) break;
        }
#endif
#if XXEMUL_ENABLE_WINDOWS && XXEMUL_ENABLE_X86
        if (emulator->windows && emulator->mode == XXEMUL_MODE_X86_32 && !emulator->halted &&
            !emulator->memory_hook && !emulator->debug_traps && !(emulator->x86_debug[5] & 0xffu) && !(emulator->x86.flags & 0x10100u)) {
            uint64_t batched = xxemul_windows_run_byte_loop(emulator->windows, instruction_limit - executed);
            if (batched) {
                executed += batched;
                continue;
            }
        }
#endif
        uint64_t retired = 0u;
        status = xxemul_step_impl(emulator, &info, instruction_limit - executed, &retired);
        if (status == XXEMUL_STATUS_OK || (status == XXEMUL_STATUS_HALTED && info.size != 0u)) {
            executed += retired != 0u ? retired : 1u;
        }
        if (status != XXEMUL_STATUS_OK) {
            if (instructions_executed != NULL) {
                *instructions_executed = executed;
            }
            return status;
        }
    }
    if (instructions_executed != NULL) {
        *instructions_executed = executed;
    }
    return XXEMUL_STATUS_LIMIT_REACHED;
}

static size_t xxemul_format_instruction(xxemul *emulator, char *buffer, size_t buffer_size)
{
    switch (emulator->arch) {
#if XXEMUL_ENABLE_IA64
        case XXEMUL_ARCH_IA64: return xxemul_ia64_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_PPC
        case XXEMUL_ARCH_PPC: return xxemul_ppc_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_SPU
        case XXEMUL_ARCH_SPU: return xxemul_spu_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_RISCV
        case XXEMUL_ARCH_RISCV: return xxemul_riscv_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_SPARC
        case XXEMUL_ARCH_SPARC: return xxemul_sparc_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_MOS65XX
        case XXEMUL_ARCH_MOS65XX: return xxemul_mos65xx_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80: return xxemul_z80_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_M680X
        case XXEMUL_ARCH_M680X: return xxemul_m680x_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_X86
        case XXEMUL_ARCH_X86: return xxemul_x86_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_ARM
        case XXEMUL_ARCH_ARM: return xxemul_arm_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_M68K
        case XXEMUL_ARCH_M68K: return xxemul_m68k_format_current(emulator, buffer, buffer_size);
#endif
#if XXEMUL_ENABLE_MIPS
        case XXEMUL_ARCH_MIPS:
            if (emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE)
                return xxemul_mips64_format_current(emulator, buffer, buffer_size);
            return xxemul_mips_format_current(emulator, buffer, buffer_size);
#endif
        default: return 0;
    }
}

/* Longest readable prefix of [address, address + wanted), at most wanted bytes. */
static size_t xxemul_disassembly_prefix(xxemul *emulator, uint64_t address, uint8_t *bytes, size_t wanted)
{
    size_t size;
    if (wanted - 1u > UINT64_MAX - address) wanted = (size_t)(UINT64_MAX - address) + 1u;
    for (size = wanted; size != 0u; --size) {
        if (xxemul_read_memory(emulator, address, bytes, size) == XXEMUL_STATUS_OK) return size;
    }
    return 0u;
}

uint32_t xxemul_disassemble_at(xxemul *emulator, uint64_t address, uint64_t pc, uint8_t *bytes, size_t bytes_capacity, char *text, size_t text_size)
{
    uint8_t code[32];
    size_t available, formatted = 0u;
    uint32_t length = 0u;
    if (text != NULL && text_size != 0u) text[0] = '\0';
    if (emulator == NULL || (bytes_capacity != 0u && bytes == NULL)) return 0u;
    memset(code, 0, sizeof(code));
    switch (emulator->arch) {
#if XXEMUL_ENABLE_X86
        case XXEMUL_ARCH_X86: {
            cdisasm_x86_instruction instruction;
            cdisasm_x86_mode mode = emulator->mode == XXEMUL_MODE_X86_16 ? CDISASM_X86_MODE_16
                                    : emulator->mode == XXEMUL_MODE_X86_32 ? CDISASM_X86_MODE_32 : CDISASM_X86_MODE_64;
            available = xxemul_disassembly_prefix(emulator, address, code, 15u);
            if (available == 0u) return 0u;
            length = cdisasm_x86_decode(emulator->cpu_id, mode, code, available, pc, &emulator->decode_flags, &instruction);
            if (length != 0u && text != NULL && text_size != 0u)
                formatted = cdisasm_x86_format_mode(&instruction, mode, CDISASM_FORMAT_SYNTAX_X86_INTEL, text, text_size);
            break;
        }
#endif
#if XXEMUL_ENABLE_ARM
        case XXEMUL_ARCH_ARM: {
            cdisasm_arm_instruction instruction;
            cdisasm_arm_decode_flags flags = CDISASM_ARM_DECODE_FLAGS_NONE_INITIALIZER;
            cdisasm_arm_mode mode = emulator->mode == XXEMUL_MODE_ARM_T32 ? CDISASM_ARM_MODE_T32
                                    : emulator->mode == XXEMUL_MODE_ARM_A64 ? CDISASM_ARM_MODE_A64 : CDISASM_ARM_MODE_A32;
            available = xxemul_disassembly_prefix(emulator, address, code, 4u);
            if (available == 0u) return 0u;
            length = cdisasm_arm_decode(emulator->cpu_id, mode, code, available, pc, &flags, &instruction);
            if (length != 0u && text != NULL && text_size != 0u)
                formatted = cdisasm_arm_format(&instruction, CDISASM_FORMAT_SYNTAX_ARM_CANONICAL, text, text_size);
            break;
        }
#endif
#if XXEMUL_ENABLE_MIPS
        case XXEMUL_ARCH_MIPS: {
            if (xxemul_mips_nano_profile(emulator)) {
                cdisasm_mips_instruction_v2 instruction;
                cdisasm_mips_decode_flags flags = emulator->decode_flags;
                flags.bitmap[0] |= CDISASM_MIPS_DECODE_FLAG_NANOMIPS;
                available = xxemul_disassembly_prefix(emulator, address, code, CDISASM_MIPS_V2_MAX_INSTRUCTION_SIZE);
                if (available == 0u) return 0u;
                length = cdisasm_mips_decode_v2(emulator->cpu_id, CDISASM_MIPS_MODE_32, code, available, pc, &flags, &instruction);
                if (length != 0u && text != NULL && text_size != 0u) formatted = cdisasm_mips_format_v2(&instruction, 0, text, text_size);
            } else {
                cdisasm_mips_instruction instruction;
                cdisasm_mips_mode mode = emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ? CDISASM_MIPS_MODE_64
                                                                                                                         : CDISASM_MIPS_MODE_32;
                if ((address & 3u) != 0u) return 0u;
                available = xxemul_disassembly_prefix(emulator, address, code, 4u);
                if (available != 4u) return 0u;
                length = cdisasm_mips_decode(emulator->cpu_id, mode, code, available, pc, &emulator->decode_flags, &instruction);
                if (length != 0u && text != NULL && text_size != 0u) formatted = cdisasm_mips_format(&instruction, 0, text, text_size);
            }
            break;
        }
#endif
#if XXEMUL_ENABLE_M68K
        case XXEMUL_ARCH_M68K: {
            cdisasm_m68k_instruction instruction;
            if ((address & 1u) != 0u) return 0u;
            available = xxemul_disassembly_prefix(emulator, address, code, CDISASM_M68K_MAX_LENGTH);
            if (available < 2u) return 0u;
            memset(&instruction, 0, sizeof(instruction));
            length = cdisasm_m68k_decode(emulator->cpu_id, 0, code, available, pc, NULL, &instruction);
            if (length != 0u && text != NULL && text_size != 0u) formatted = cdisasm_m68k_format(&instruction, 0, text, text_size);
            break;
        }
#endif
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80: {
            cdisasm_z80_instruction instruction;
            int intel_mnemonics = emulator->cpu_id == CDISASM_Z80_CPU_8080 || emulator->cpu_id == CDISASM_Z80_CPU_8085;
            available = xxemul_disassembly_prefix(emulator, address, code, CDISASM_Z80_MAX_LENGTH);
            if (available == 0u) return 0u;
            length = cdisasm_z80_decode(emulator->cpu_id, emulator->decode_mode, code, available, pc, &emulator->decode_flags, &instruction);
            if (length != 0u && text != NULL && text_size != 0u)
                formatted = cdisasm_z80_format(&instruction, intel_mnemonics ? CDISASM_Z80_FORMAT_INTEL_MNEMONICS : 0u, text, text_size);
            break;
        }
#endif
        default: return 0u;
    }
    if (length == 0u || length > available || (text != NULL && text_size != 0u && formatted == 0u)) {
        if (text != NULL && text_size != 0u) text[0] = '\0';
        return 0u;
    }
    if (bytes != NULL) memcpy(bytes, code, length < bytes_capacity ? length : bytes_capacity);
    return length;
}

size_t xxemul_format_current(xxemul *emulator, char *buffer, size_t buffer_size)
{
    char text[512];
    size_t length;
    if (buffer && buffer_size) buffer[0] = '\0';
    if (!emulator || emulator->halted) return 0;
    if (buffer && buffer_size >= sizeof(text)) return xxemul_format_instruction(emulator, buffer, buffer_size);
    /* Some architecture formatters require room for the complete instruction.
     * Preserve the public size-query and truncated-output contract for all CPUs. */
    length = xxemul_format_instruction(emulator, text, sizeof(text));
    if (buffer && buffer_size) {
        size_t used = length < buffer_size ? length : buffer_size - 1;
        memcpy(buffer, text, used);
        buffer[used] = '\0';
    }
    return length;
}

xxemul_status xxemul_set_output_callback(xxemul *emulator, xxemul_output_callback callback, void *context)
{
    if (emulator == NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->stream_output = callback;
    emulator->stream_output_context = context;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_flush_output(xxemul *emulator)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows) xxemul_windows_flush_output(emulator->windows);
#endif
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_windows_fault_dispatch(xxemul *emulator, int enabled)
{
    if (!emulator || (enabled != 0 && enabled != 1)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_WINDOWS && enabled) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    emulator->windows_fault_dispatch = enabled;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_memory_metrics(xxemul *emulator, xxemul_memory_metrics *metrics)
{
    if (!emulator || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->memory_metrics = metrics;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_memory_hook(xxemul *emulator, xxemul_memory_hook hook, void *context)
{
    if (emulator == NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->memory_hook = hook;
    emulator->memory_hook_context = context;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_debug_traps(xxemul *emulator, int enabled)
{
    if (emulator == NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->debug_traps = enabled != 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_x86_linear_address(const xxemul *emulator, unsigned segment_index, uint64_t offset, uint64_t *address)
{
    if (emulator == NULL || address == NULL || emulator->arch != XXEMUL_ARCH_X86 || segment_index >= XXEMUL_X86_SEGMENT_COUNT) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (((XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16) && emulator->dos_mode) || emulator->x86_segmented) {
        if (emulator->dos_segments[segment_index].valid) {
            *address = (uint64_t)emulator->dos_segments[segment_index].base + (offset & UINT32_MAX);
        } else {
#if XXEMUL_ENABLE_MSDOS
            if (emulator->win16 || emulator->x86_segmented) return XXEMUL_STATUS_ADDRESS_FAULT;
            *address = xxemul_dos_physical(emulator, emulator->x86.segment[segment_index], (uint16_t)offset);
#else
            return XXEMUL_STATUS_ADDRESS_FAULT;
#endif
        }
        return XXEMUL_STATUS_OK;
    }
    /* Flat modes: only FS/GS carry a base (Windows TEB / Linux TLS), added to
     * the offset exactly as guest memory operands do. */
    {
        uint64_t base = 0;
        (void)xxemul_x86_get_segment_base(emulator, segment_index, &base);
        *address = offset + base;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_current_address(const xxemul *emulator, uint64_t *address)
{
    if (emulator == NULL || address == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    switch (emulator->arch) {
#if XXEMUL_ENABLE_IA64
        case XXEMUL_ARCH_IA64: *address = emulator->ia64.ip; return XXEMUL_STATUS_OK;
#endif
        case XXEMUL_ARCH_PPC: *address = emulator->ppc.pc; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_SPU: *address = emulator->spu.pc; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_RISCV: *address = emulator->riscv.pc; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_SPARC: *address = emulator->sparc.pc; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_MOS65XX: *address = emulator->mos65xx.pc; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_Z80: *address = emulator->z80.pc; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_M680X: *address = emulator->m680x.pc; return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        *address = emulator->arm.pc;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_MIPS) {
        *address = emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ? emulator->mips64.pc : emulator->mips.pc;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_M68K) {
        *address = emulator->m68k.pc;
        return XXEMUL_STATUS_OK;
    }
    return xxemul_x86_linear_address(emulator, XXEMUL_X86_CS, emulator->x86.ip, address);
}

xxemul_status xxemul_get_stack_address(const xxemul *emulator, uint64_t *address)
{
    uint64_t mask, offset;
    if (emulator == NULL || address == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    switch (emulator->arch) {
#if XXEMUL_ENABLE_IA64
        case XXEMUL_ARCH_IA64: *address = emulator->ia64.gr[12]; return XXEMUL_STATUS_OK;
#endif
        case XXEMUL_ARCH_PPC: *address = emulator->ppc.gpr[1] & (emulator->decode_mode == 64 ? UINT64_MAX : UINT32_MAX); return XXEMUL_STATUS_OK;
#if XXEMUL_ENABLE_SPU
        case XXEMUL_ARCH_SPU: *address = xxemul_spu_stack_address(emulator); return XXEMUL_STATUS_OK;
#endif
        case XXEMUL_ARCH_RISCV: *address = emulator->riscv.x[2] & (emulator->decode_mode == 64 ? UINT64_MAX : UINT32_MAX); return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_SPARC: *address = emulator->decode_mode == 64 ? emulator->sparc.r[14] + 2047 : (uint32_t)emulator->sparc.r[14]; return XXEMUL_STATUS_OK;
        case XXEMUL_ARCH_MOS65XX: *address = emulator->mos65xx.sp; return XXEMUL_STATUS_OK;
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80: *address = xxemul_z80_stack_address(emulator); return XXEMUL_STATUS_OK;
#endif
        case XXEMUL_ARCH_M680X: *address = emulator->m680x.sp; return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        *address = emulator->arm.sp & (emulator->mode == XXEMUL_MODE_ARM_A64 ? UINT64_MAX : UINT32_MAX);
        return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_MIPS) {
        *address = emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ? emulator->mips64.gpr[29] : emulator->mips.gpr[29];
        return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_M68K) {
        *address = emulator->m68k.a[7];
        return XXEMUL_STATUS_OK;
    }
    mask = emulator->mode == XXEMUL_MODE_X86_16 ? UINT16_MAX : emulator->mode == XXEMUL_MODE_X86_32 ? UINT32_MAX : UINT64_MAX;
    /* Match xxemul_x86_stack_mask: SS.B controls protected-mode stack
     * addressing independently of the current code segment's width. */
    if ((((XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16) && emulator->dos_mode) || emulator->x86_segmented) && emulator->dos_segments[XXEMUL_X86_SS].valid) {
        mask = (emulator->dos_segments[XXEMUL_X86_SS].flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    }
    offset = emulator->x86.gpr[XXEMUL_X86_RSP] & mask;
    if (((XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16) && emulator->dos_mode) || emulator->x86_segmented) {
        if (emulator->x86_segmented && !emulator->dos_segments[XXEMUL_X86_SS].valid) return XXEMUL_STATUS_ADDRESS_FAULT;
        uint64_t base = emulator->dos_segments[XXEMUL_X86_SS].valid ? emulator->dos_segments[XXEMUL_X86_SS].base : (uint32_t)emulator->x86.segment[XXEMUL_X86_SS] << 4u;
        /* Guest stack accesses wrap the segment sum to 32 bits. With paging
         * disabled their remaining address translation is the A20 gate. Do
         * not mask linear bit 20 before paging, whose page tables use it. */
        uint32_t linear = (uint32_t)(base + offset);
        if (!emulator->x86_segmented && (emulator->dos_cr0 & UINT32_C(0x80000000)) == 0u && (emulator->dos_port_92 & 2u) == 0u) linear &= ~UINT32_C(0x100000);
        *address = linear;
        return XXEMUL_STATUS_OK;
    }
    *address = offset;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_x86_get_segment_base(const xxemul *emulator, unsigned segment_index, uint64_t *base)
{
    if (emulator == NULL || base == NULL || emulator->arch != XXEMUL_ARCH_X86 || segment_index >= XXEMUL_X86_SEGMENT_COUNT) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (((XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16) && emulator->dos_mode) || emulator->x86_segmented) return xxemul_x86_linear_address(emulator, segment_index, 0, base);
    *base = 0;
    /* Match the effective-address calculation used by x86 guest accesses. */
    if (segment_index == XXEMUL_X86_FS || segment_index == XXEMUL_X86_GS) {
        if (XXEMUL_ENABLE_WINDOWS && emulator->windows != NULL) {
            *base = xxemul_windows_segment_base(emulator->windows, (uint8_t)segment_index);
#if XXEMUL_ENABLE_ELF
        } else if (emulator->linux_process != NULL) {
            *base = xxemul_linux_segment_base(emulator->linux_process, segment_index, emulator->x86.segment[segment_index]);
#endif
#if XXEMUL_ENABLE_OS2
        } else if (emulator->os2 != NULL && segment_index == XXEMUL_X86_FS) {
            *base = xxemul_os2_tib(emulator->os2);
#endif
        }
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_windows_teb(const xxemul *emulator, uint64_t *address)
{
    if (emulator == NULL || address == NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *address = 0;
    if (!XXEMUL_ENABLE_WINDOWS || emulator->windows == NULL) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    *address = xxemul_windows_teb_address(emulator->windows);
    return XXEMUL_STATUS_OK;
}

int xxemul_is_halted(const xxemul *emulator)
{
    return emulator == NULL || emulator->halted;
}

const char *xxemul_symbol_name(const xxemul *emulator, uint64_t address)
{
    if (emulator == NULL) return NULL;
#if XXEMUL_ENABLE_ELF
    if (emulator->elf_names) return xxemul_elf_symbol_name(emulator, address);
#endif
    if (emulator->m68k_labels) {
        const char *label = m68k_label_at(emulator->m68k_labels, address);
        if (label) return strchr(label, '!') + 1;
    }
#if XXEMUL_ENABLE_AMIGAOS
    if (emulator->amigaos != NULL) return xxemul_amigaos_symbol(emulator->amigaos, address);
#endif
#if XXEMUL_ENABLE_DARWIN
    if (emulator->darwin != NULL) return xxemul_darwin_symbol(emulator->darwin, address);
#endif
#if XXEMUL_ENABLE_OS2
    if (emulator->os2 != NULL) return xxemul_os2_symbol(emulator->os2, address);
#endif
#if XXEMUL_ENABLE_WIN16
    if (emulator->win16) return xxemul_win16_symbol(emulator->win16, address);
#endif
    if (XXEMUL_ENABLE_WINDOWS && emulator->windows != NULL) return xxemul_windows_thunk_name(emulator, address);
    return NULL;
}

const char *xxemul_symbol_qualified_name(const xxemul *emulator, uint64_t address)
{
    if (emulator && emulator->m68k_labels) {
        const char *label = m68k_label_at(emulator->m68k_labels, address);
        if (label) return label;
    }
    if (XXEMUL_ENABLE_WINDOWS && emulator != NULL && emulator->windows != NULL) return xxemul_windows_thunk_qualified_name(emulator, address);
    return xxemul_symbol_name(emulator, address);
}

/* Machine save-state (xxemul_save_state / xxemul_load_state). */
#include "xxemul_state.inc"

/* fork: a machine with a copy of the memory. The process is the caller's to add. */
xxemul *xxemul_clone_machine(const xxemul *emulator)
{
    xxemul *copy = xx_mem_alloc(sizeof(*copy));
    if (copy == NULL) return NULL;
    memcpy(copy, emulator, sizeof(*copy));
    xxemul_state_clear_host_fields(copy);
    copy->in_step = 0;
    copy->dos_context_transfer = 0;
    copy->output_callback = emulator->output_callback;
    copy->output_context = emulator->output_context;
    copy->stream_output = emulator->stream_output;
    copy->stream_output_context = emulator->stream_output_context;
    copy->console_file = emulator->console_file;
    copy->console_file_context = emulator->console_file_context;
    copy->memory_hook = emulator->memory_hook;
    copy->memory_hook_context = emulator->memory_hook_context;
    copy->debug_traps = emulator->debug_traps;
    copy->console_mode = emulator->console_mode;
    memcpy(copy->output_kind, emulator->output_kind, sizeof(emulator->output_kind));
    if (emulator->region_data != NULL) {
        copy->region_data = xx_mem_alloc(emulator->region_size ? emulator->region_size : 1u);
        if (copy->region_data == NULL) goto failed;
        memcpy(copy->region_data, emulator->region_data, emulator->region_size);
    }
    if (emulator->linux_root != NULL) {
        const size_t size = strlen(emulator->linux_root) + 1u;
        copy->linux_root = (char *)malloc(size);
        if (copy->linux_root == NULL) goto failed;
        memcpy(copy->linux_root, emulator->linux_root, size);
    }
    return copy;
failed:
    xxemul_destroy(copy);
    return NULL;
}

/* The memory was changed behind the processor's back. */
void xxemul_forget_code(xxemul *emulator)
{
    xx_mem_free(emulator->x86_decode_cache);
    emulator->x86_decode_cache = NULL;
}

/* exec: the new machine takes the address of the old one. */
void xxemul_exchange_machines(xxemul *left, xxemul *right)
{
    uint8_t *a = (uint8_t *)left, *b = (uint8_t *)right, hold[4096];
    xxemul_net *net;
    size_t at;
    for (at = 0; at < sizeof(*left); at += sizeof(hold)) {
        const size_t part = sizeof(*left) - at < sizeof(hold) ? sizeof(*left) - at : sizeof(hold);
        memcpy(hold, a + at, part);
        memcpy(a + at, b + at, part);
        memcpy(b + at, hold, part);
    }
    net = left->net; /* the network stays */
    left->net = right->net;
    right->net = net;
#if XXEMUL_ENABLE_ELF
    xxemul_elf_primary_moved(left);
    xxemul_elf_primary_moved(right);
#endif
}
