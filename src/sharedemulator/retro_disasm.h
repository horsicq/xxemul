#ifndef CX_RETRO_DISASM_H
#define CX_RETRO_DISASM_H

/* Instruction trace and Disassembly view shared by the retro front ends.
 * Decoding uses xxemul_disassemble_at, i.e. cdisasm with the guest CPU's
 * current profile and execution mode. */

#include "guest_machine.h"

#include <stdio.h>
#include <xxemul/xxemul.h>

enum { RETRO_DISASM_MAX_BYTES = 16, RETRO_DISASM_TEXT = 192, RETRO_DISASM_LINE = 320 };
#define RETRO_TRACE_DEFAULT_LIMIT 100000u

typedef struct retro_disasm_line {
    uint64_t address;   /* Linear guest address of the first byte. */
    uint64_t pc;        /* Decoder address: the x86 code-segment offset, otherwise address. */
    unsigned segment;   /* x86 CS selector or paragraph, when segmented is nonzero. */
    int segmented;      /* Nonzero when address differs from pc (x86 segmented modes). */
    unsigned size;      /* Encoded size; the readable byte count for an undecodable unit. */
    int decoded;        /* Zero for unreadable or undecodable bytes. */
    int current;        /* Nonzero for the instruction at the CPU's current address. */
    uint8_t bytes[RETRO_DISASM_MAX_BYTES];
    char text[RETRO_DISASM_TEXT];
} retro_disasm_line;

/* Decodes the instruction at the CPU's current address. Returns nonzero on success. */
int retro_disasm_current(xxemul *cpu, retro_disasm_line *line);
/* Decodes count rows forward from a linear address. An unreadable or undecodable
 * unit becomes one row with decoded == 0. Returns the number of rows written. */
size_t retro_disasm_forward(xxemul *cpu, uint64_t address, uint64_t pc, size_t count, retro_disasm_line *lines);
/* Instructions around the current address: up to before rows that decode
 * exactly into it, the current row, then rows after it. */
size_t retro_disasm_window(xxemul *cpu, size_t before, size_t after, retro_disasm_line *lines, size_t capacity);
/* "ADDRESS[ SSSS:OOOO]  BYTES  TEXT" with uppercase hex and a 2-space gap. */
void retro_disasm_format(xxemul *cpu, const retro_disasm_line *line, char *buffer, size_t size);
/* Address-space size used by the Disassembly view in the current CPU mode. */
uint64_t retro_disasm_space(xxemul *cpu);
/* Human-readable CPU family and mode, e.g. "x86 16-bit". */
const char *retro_disasm_mode_name(xxemul *cpu);
/* Writes the Disassembly view of the guest's current state as text. */
int retro_disasm_write_view(guest_machine *guest, const char *title, const char *path);

typedef struct retro_trace {
    FILE *file;
    int owned, enabled, failed;
    int registers;   /* append the x86 register file to each line (RETRO_TRACE_REGS, or forced by a front end) */
    uint64_t limit, count;
} retro_trace;

/* limit 0 disables tracing; path NULL selects stderr. */
int retro_trace_open(retro_trace *trace, uint64_t limit, const char *path, char *error, size_t error_size);
void retro_trace_close(retro_trace *trace);
/* guest_run with one trace line per executed instruction while tracing is enabled. */
guest_result retro_trace_run(retro_trace *trace, guest_machine *guest, size_t instructions, uint64_t *executed);
/* Writes one trace line for the instruction about to execute on cpu (for guests that
 * run native code inside a service call). Returns zero when tracing stopped. */
int retro_trace_instruction(retro_trace *trace, xxemul *cpu);

#endif
