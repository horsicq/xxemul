/* SPDX-License-Identifier: MIT */
#include "retro_disasm.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

static int wide_addresses(xxemul *cpu)
{
    xxemul_mode mode = xxemul_get_mode(cpu);
    return mode == XXEMUL_MODE_X86_64 || mode == XXEMUL_MODE_ARM_A64 || mode == XXEMUL_MODE_MIPS64 || mode == XXEMUL_MODE_MIPS64_BE;
}

static unsigned address_digits(xxemul *cpu)
{
    if (wide_addresses(cpu)) return 16u;
    return xxemul_get_arch(cpu) == XXEMUL_ARCH_Z80 ? 4u : 8u;
}

/* Smallest step used to skip bytes that do not decode. */
static unsigned decode_unit(xxemul *cpu)
{
    switch (xxemul_get_arch(cpu)) {
    case XXEMUL_ARCH_X86:
    case XXEMUL_ARCH_Z80: return 1u;
    case XXEMUL_ARCH_M68K: return 2u;
    case XXEMUL_ARCH_ARM: return xxemul_get_mode(cpu) == XXEMUL_MODE_ARM_T32 ? 2u : 4u;
    default: return 4u;
    }
}

/* Longest encoding the view searches back over for variable-length CPUs. */
static unsigned longest_instruction(xxemul *cpu)
{
    switch (xxemul_get_arch(cpu)) {
    case XXEMUL_ARCH_X86: return 15u;
    case XXEMUL_ARCH_M68K: return 10u;
    case XXEMUL_ARCH_Z80: return 4u;
    case XXEMUL_ARCH_ARM: return 4u;
    default: return 4u;
    }
}

uint64_t retro_disasm_space(xxemul *cpu)
{
    if (!cpu) return 0;
    if (xxemul_get_arch(cpu) == XXEMUL_ARCH_Z80) return xxemul_get_mode(cpu) == XXEMUL_MODE_Z80_24 ? UINT64_C(0x1000000) : UINT64_C(0x10000);
    return wide_addresses(cpu) ? UINT64_C(0x1000000000000) : UINT64_C(0x100000000);
}

const char *retro_disasm_mode_name(xxemul *cpu)
{
    if (!cpu) return "no CPU";
    switch (xxemul_get_mode(cpu)) {
    case XXEMUL_MODE_X86_16: return "x86 16-bit";
    case XXEMUL_MODE_X86_32: return "x86 32-bit";
    case XXEMUL_MODE_X86_64: return "x86 64-bit";
    case XXEMUL_MODE_ARM_A32: return "ARM A32";
    case XXEMUL_MODE_ARM_T32: return "ARM T32 (Thumb)";
    case XXEMUL_MODE_ARM_A64: return "AArch64";
    case XXEMUL_MODE_MIPS32: return "MIPS32 little-endian";
    case XXEMUL_MODE_MIPS32_BE: return "MIPS32 big-endian";
    case XXEMUL_MODE_MIPS64: return "MIPS64 little-endian";
    case XXEMUL_MODE_MIPS64_BE: return "MIPS64 big-endian";
    case XXEMUL_MODE_M68K_68000: return "M68000";
    case XXEMUL_MODE_Z80_16:
    case XXEMUL_MODE_Z80_24: {
        uint32_t id = xxemul_get_cpu(cpu);
        /* cdisasm Z80-group ordinals 2 and 3 are the Intel 8080 and 8085. */
        return (id & 0xffffu) == 2u ? "Intel 8080" : (id & 0xffffu) == 3u ? "Intel 8085" : "Z80";
    }
    default: return "unknown CPU mode";
    }
}

static int current_location(xxemul *cpu, uint64_t *address, uint64_t *pc, unsigned *segment, int *segmented)
{
    *segment = 0;
    *segmented = 0;
    if (xxemul_get_current_address(cpu, address) != XXEMUL_STATUS_OK) return 0;
    *pc = *address;
    if (xxemul_get_arch(cpu) == XXEMUL_ARCH_X86) {
        xxemul_x86_state state;
        if (xxemul_get_x86_state(cpu, &state) != XXEMUL_STATUS_OK) return 0;
        *pc = state.ip;
        *segment = state.segment[XXEMUL_X86_CS];
        *segmented = *pc != *address || (xxemul_get_mode(cpu) == XXEMUL_MODE_X86_16);
    }
    return 1;
}

static void decode_row(xxemul *cpu, uint64_t address, uint64_t pc, unsigned segment, int segmented, retro_disasm_line *line)
{
    memset(line, 0, sizeof(*line));
    line->address = address;
    line->pc = pc;
    line->segment = segment;
    line->segmented = segmented;
    line->size = xxemul_disassemble_at(cpu, address, pc, line->bytes, sizeof(line->bytes), line->text, sizeof(line->text));
    if (line->size) {
        line->decoded = 1;
        return;
    }
    unsigned unit = decode_unit(cpu);
    unsigned readable = 0;
    while (readable < unit && xxemul_read_memory(cpu, address + readable, line->bytes + readable, 1) == XXEMUL_STATUS_OK) ++readable;
    line->size = unit;
    snprintf(line->text, sizeof(line->text), "%s", readable == unit ? "(bad)" : "(unreadable)");
    if (readable != unit) memset(line->bytes, 0, sizeof(line->bytes));
}

int retro_disasm_current(xxemul *cpu, retro_disasm_line *line)
{
    uint64_t address, pc;
    unsigned segment;
    int segmented;
    memset(line, 0, sizeof(*line));
    if (!cpu || !current_location(cpu, &address, &pc, &segment, &segmented)) return 0;
    decode_row(cpu, address, pc, segment, segmented, line);
    line->current = 1;
    return line->decoded;
}

size_t retro_disasm_forward(xxemul *cpu, uint64_t address, uint64_t pc, size_t count, retro_disasm_line *lines)
{
    uint64_t current = UINT64_MAX, current_pc, space;
    unsigned segment = 0;
    int segmented = 0;
    size_t n = 0;
    if (!cpu || !lines) return 0;
    space = retro_disasm_space(cpu);
    if (!current_location(cpu, &current, &current_pc, &segment, &segmented)) current = UINT64_MAX;
    if (!segmented) segment = 0;
    else if (address - pc != current - current_pc) segmented = 0; /* Another segment: show linear only. */
    while (n < count && address < space) {
        decode_row(cpu, address, pc, segment, segmented, &lines[n]);
        lines[n].current = address == current;
        address += lines[n].size;
        pc += lines[n].size;
        ++n;
    }
    return n;
}

/* Number of whole instructions decoded from start that end exactly at target, or 0. */
static size_t rows_to(xxemul *cpu, uint64_t start, uint64_t pc, uint64_t target)
{
    size_t rows = 0;
    while (start < target) {
        uint32_t size = xxemul_disassemble_at(cpu, start, pc, NULL, 0, NULL, 0);
        if (!size) return 0;
        start += size;
        pc += size;
        ++rows;
    }
    return start == target ? rows : 0;
}

size_t retro_disasm_window(xxemul *cpu, size_t before, size_t after, retro_disasm_line *lines, size_t capacity)
{
    uint64_t address, pc, start, start_pc;
    unsigned segment, unit, longest;
    int segmented;
    size_t best = 0;
    if (!cpu || !lines || !capacity || !current_location(cpu, &address, &pc, &segment, &segmented)) return 0;
    if (before >= capacity) before = capacity - 1;
    if (after > capacity - before - 1) after = capacity - before - 1;
    unit = decode_unit(cpu);
    longest = longest_instruction(cpu);
    start = address;
    start_pc = pc;
    if (unit == longest && !(xxemul_get_arch(cpu) == XXEMUL_ARCH_MIPS && (address & 3u))) {
        /* Fixed-width code: the previous rows are simply earlier words. */
        uint64_t back = (uint64_t)before * unit;
        if (back > pc) back = pc - pc % unit;
        best = (size_t)(back / unit);
        start = address - back;
        start_pc = pc - back;
    } else {
        /* Variable-length code: take the farthest start whose linear decode
         * lands exactly on the current instruction within the wanted rows. */
        uint64_t limit = (uint64_t)before * longest;
        for (uint64_t back = unit; back <= limit && back <= pc; back += unit) {
            size_t rows = rows_to(cpu, address - back, pc - back, address);
            if (rows && rows <= before && rows >= best) {
                best = rows;
                start = address - back;
                start_pc = pc - back;
            }
        }
    }
    return retro_disasm_forward(cpu, start, start_pc, best + 1 + after, lines);
}

void retro_disasm_format(xxemul *cpu, const retro_disasm_line *line, char *buffer, size_t size)
{
    char bytes[RETRO_DISASM_MAX_BYTES * 3 + 1] = {0};
    char location[32] = {0};
    size_t used = 0;
    unsigned shown = line->size < RETRO_DISASM_MAX_BYTES ? line->size : RETRO_DISASM_MAX_BYTES;
    for (unsigned i = 0; i < shown; ++i) {
        if (!line->decoded && !strcmp(line->text, "(unreadable)")) used += (size_t)snprintf(bytes + used, sizeof(bytes) - used, "%s??", i ? " " : "");
        else used += (size_t)snprintf(bytes + used, sizeof(bytes) - used, "%s%02X", i ? " " : "", line->bytes[i]);
    }
    if (line->segmented) snprintf(location, sizeof(location), " %04X:%0*" PRIX64, line->segment & 0xffffu, line->pc > 0xffffu ? 8 : 4, line->pc);
    snprintf(buffer, size, "%0*" PRIX64 "%s  %-23s  %s", (int)address_digits(cpu), line->address, location, bytes, line->text);
}

static FILE *open_utf8(const char *path, const char *mode)
{
#ifdef _WIN32
    wchar_t wide_mode[8];
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!length || strlen(mode) >= sizeof(wide_mode) / sizeof(wide_mode[0])) return NULL;
    wchar_t *wide = malloc((size_t)length * sizeof(*wide));
    if (!wide) return NULL;
    FILE *file = NULL;
    for (size_t i = 0; i <= strlen(mode); ++i) wide_mode[i] = (wchar_t)(unsigned char)mode[i];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, length)) file = _wfopen(wide, wide_mode);
    free(wide);
    return file;
#else
    return fopen(path, mode);
#endif
}

#ifdef CX_RETRO_GUEST_CPU
int retro_disasm_write_view(guest_machine *guest, const char *title, const char *path)
{
    retro_disasm_line lines[64];
    char text[RETRO_DISASM_LINE];
    xxemul *cpu = guest ? guest_cpu(guest) : NULL;
    FILE *file = open_utf8(path, "wb");
    if (!file) return 0;
    int ok;
    if (!cpu) {
        ok = fprintf(file, "; %s Disassembly view: no native CPU state\n", title) > 0;
    } else {
        uint64_t address = 0;
        size_t count = retro_disasm_window(cpu, 16, 23, lines, sizeof(lines) / sizeof(lines[0]));
        xxemul_get_current_address(cpu, &address);
        ok = fprintf(file, "; %s Disassembly view: %s, current 0x%" PRIX64 "\n", title, retro_disasm_mode_name(cpu), address) > 0;
        for (size_t i = 0; ok && i < count; ++i) {
            retro_disasm_format(cpu, &lines[i], text, sizeof(text));
            ok = fprintf(file, "%s%s\n", lines[i].current ? "=> " : "   ", text) > 0;
        }
    }
    return fclose(file) == 0 && ok;
}
#else
int retro_disasm_write_view(guest_machine *guest, const char *title, const char *path)
{
    (void)guest;
    FILE *file = open_utf8(path, "wb");
    if (!file) return 0;
    int ok = fprintf(file, "; %s Disassembly view: not available for this guest backend\n", title) > 0;
    return fclose(file) == 0 && ok;
}
#endif

int retro_trace_open(retro_trace *trace, uint64_t limit, const char *path, char *error, size_t error_size)
{
    memset(trace, 0, sizeof(*trace));
    if (!limit) return 1;
    trace->limit = limit;
    trace->enabled = 1;
    trace->registers = getenv("RETRO_TRACE_REGS") != NULL;
    if (path) {
        trace->file = open_utf8(path, "wb");
        if (!trace->file) {
            snprintf(error, error_size, "cannot create trace file '%s'", path);
            trace->enabled = 0;
            return 0;
        }
        trace->owned = 1;
    } else {
        trace->file = stderr;
    }
    return 1;
}

void retro_trace_close(retro_trace *trace)
{
    if (!trace->file) return;
    if (trace->owned) {
        if (fclose(trace->file) != 0) trace->failed = 1;
    } else {
        fflush(trace->file);
    }
    trace->file = NULL;
    trace->enabled = 0;
}

/* Each trace line also shows the x86 registers before the instruction runs when
 * RETRO_TRACE_REGS=1 or a front end forced it (retro_trace.registers). */
static void trace_registers(xxemul *cpu, char *text, size_t size, int registers)
{
    xxemul_x86_state state;
    size_t used;
    if (!registers || xxemul_get_x86_state(cpu, &state) != XXEMUL_STATUS_OK) return;
    used = strlen(text);
    if (used >= size) return;
    snprintf(text + used, size - used, "  ; ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x bp=%04x sp=%04x ds=%04x es=%04x ss=%04x fl=%04x",
             (unsigned)(uint16_t)state.gpr[0], (unsigned)(uint16_t)state.gpr[3], (unsigned)(uint16_t)state.gpr[1], (unsigned)(uint16_t)state.gpr[2],
             (unsigned)(uint16_t)state.gpr[6], (unsigned)(uint16_t)state.gpr[7], (unsigned)(uint16_t)state.gpr[5], (unsigned)(uint16_t)state.gpr[4],
             (unsigned)state.segment[XXEMUL_X86_DS], (unsigned)state.segment[XXEMUL_X86_ES], (unsigned)state.segment[XXEMUL_X86_SS], (unsigned)(uint16_t)state.flags);
}

static void trace_emit(retro_trace *trace, const char *text)
{
    if (fprintf(trace->file, "%s\n", text) < 0) trace->failed = 1;
    if (++trace->count == trace->limit) {
        if (fprintf(trace->file, "; trace limit of %" PRIu64 " instructions reached\n", trace->limit) < 0) trace->failed = 1;
        fflush(trace->file);
        trace->enabled = 0;
    }
}

int retro_trace_instruction(retro_trace *trace, xxemul *cpu)
{
    retro_disasm_line line;
    if (!trace || !trace->enabled || !cpu) return 0;
    char text[RETRO_DISASM_LINE];
    retro_disasm_current(cpu, &line);
    retro_disasm_format(cpu, &line, text, sizeof(text));
    trace_registers(cpu, text, sizeof(text), trace->registers);
    trace_emit(trace, text);
    return trace->enabled;
}

guest_result retro_trace_run(retro_trace *trace, guest_machine *guest, size_t instructions, uint64_t *executed)
{
#ifdef CX_RETRO_GUEST_CPU
    guest_result state = GUEST_RUNNING;
    uint64_t total = 0;
    if (!trace || !trace->enabled) return guest_run(guest, instructions, executed);
    while (total < instructions && trace->enabled) {
        retro_disasm_line line;
        char text[RETRO_DISASM_LINE];
        uint64_t done = 0;
        xxemul *cpu = guest_cpu(guest);
        if (!cpu) break;
        /* Format first: a Linux exec transition replaces the CPU inside guest_run. */
        retro_disasm_current(cpu, &line);
        retro_disasm_format(cpu, &line, text, sizeof(text));
        trace_registers(cpu, text, sizeof(text), trace->registers);
        state = guest_run(guest, 1, &done);
        if (done) {
            trace_emit(trace, text);
            total += done;
        }
        if (state != GUEST_RUNNING || !done) {
            if (executed) *executed = total;
            return state;
        }
    }
    if (total < instructions) {
        uint64_t rest = 0;
        state = guest_run(guest, instructions - (size_t)total, &rest);
        total += rest;
    }
    if (executed) *executed = total;
    return state;
#else
    (void)trace;
    return guest_run(guest, instructions, executed);
#endif
}
