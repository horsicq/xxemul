/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include "xxemul_internal.h"
#include "xxemul_dos_files.h"
#include "../xxemul_dos_fcb.h"

#include <string.h>
#include <time.h>

#define XXEMUL_DOS_CF UINT64_C(1)
#define XXEMUL_DOS_MCB_START 0x0813u
#define XXEMUL_DOS_MCB_END 0xa000u
#define XXEMUL_DOS_TRUENAME_SIZE 128u

static void xxemul_dos_set_ax(xxemul *emulator, uint16_t value);

struct dos_fcb_input {
    xxemul *emulator;
    uint16_t segment, offset;
};

static xxemul_status read_dos_fcb_byte(void *context, size_t offset, uint8_t *byte)
{
    struct dos_fcb_input *input = context;
    if (offset >= 0x10000u) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t address = xxemul_dos_guest_address(input->emulator, input->segment, (uint16_t)(input->offset + offset));
    return xxemul_read_memory(input->emulator, address, byte, 1u);
}

static xxemul_status xxemul_dos_parse_fcb(xxemul *emulator)
{
    xxemul_x86_state *state = &emulator->x86;
    struct dos_fcb_input input = {emulator, state->segment[XXEMUL_X86_DS], (uint16_t)state->gpr[XXEMUL_X86_RSI]};
    uint16_t di = (uint16_t)state->gpr[XXEMUL_X86_RDI];
    uint16_t es = state->segment[XXEMUL_X86_ES];
    uint8_t fcb[16], result;
    size_t consumed;
    for (size_t i = 0u; i < sizeof(fcb); ++i) {
        xxemul_status status = xxemul_read_memory(emulator, xxemul_dos_guest_address(emulator, es, (uint16_t)(di + i)), fcb + i, 1u);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    xxemul_status status = xxemul_dos_fcb_parse(read_dos_fcb_byte, &input, (uint8_t)state->gpr[XXEMUL_X86_RAX], fcb, &consumed, &result);
    if (status != XXEMUL_STATUS_OK) return status;
    for (size_t i = 0u; i < sizeof(fcb); ++i) {
        status = xxemul_write_memory(emulator, xxemul_dos_guest_address(emulator, es, (uint16_t)(di + i)), fcb + i, 1u);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    state->gpr[XXEMUL_X86_RSI] = (state->gpr[XXEMUL_X86_RSI] & ~UINT64_C(0xffff)) | (uint16_t)(input.offset + consumed);
    state->gpr[XXEMUL_X86_RAX] = (state->gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | result;
    return XXEMUL_STATUS_OK;
}

void xxemul_dos_init_default_fcbs(xxemul *emulator, const uint16_t tail_offsets[2])
{
    /* Reuse DOS's filename parser and retain the guest's entry registers. */
    xxemul_x86_state entry = emulator->x86;
    emulator->x86.segment[XXEMUL_X86_DS] = emulator->psp_segment;
    emulator->x86.segment[XXEMUL_X86_ES] = emulator->psp_segment;
    for (unsigned index = 0; index < 2u; ++index) {
        emulator->x86.gpr[XXEMUL_X86_RAX] = 1u;
        emulator->x86.gpr[XXEMUL_X86_RSI] = tail_offsets[index];
        emulator->x86.gpr[XXEMUL_X86_RDI] = 0x5cu + index * 16u;
        (void)xxemul_dos_parse_fcb(emulator);
    }
    emulator->x86 = entry;
}

static int xxemul_dos_local_time(const xxemul *emulator, struct tm *result)
{
    time_t now = (time_t)xxemul_guest_unixtime(emulator);

    if (now == (time_t)-1) return 0;
#if defined(_WIN32)
    return localtime_s(result, &now) == 0;
#else
    return localtime_r(&now, result) != NULL;
#endif
}

static uint16_t xxemul_dos_read_word(const uint8_t *data)
{
    return (uint16_t)(data[0] | ((uint16_t)data[1] << 8));
}

static void xxemul_dos_write_word(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
}

static uint8_t *xxemul_dos_mcb(xxemul *emulator, uint16_t segment)
{
    if (segment < XXEMUL_DOS_MCB_START || segment >= XXEMUL_DOS_MCB_END) {
        return NULL;
    }
    return emulator->region_data + ((uint32_t)segment << 4);
}

static int xxemul_dos_mcb_next(xxemul *emulator, uint16_t segment, uint16_t *next)
{
    uint8_t *mcb = xxemul_dos_mcb(emulator, segment);
    uint32_t after;

    if (mcb == NULL || (mcb[0] != 'M' && mcb[0] != 'Z')) {
        return 0;
    }
    after = (uint32_t)segment + 1u + xxemul_dos_read_word(mcb + 3u);
    if (after > XXEMUL_DOS_MCB_END || (mcb[0] == 'M' && after >= XXEMUL_DOS_MCB_END)) {
        return 0;
    }
    *next = (uint16_t)after;
    return 1;
}

static void xxemul_dos_result(xxemul *emulator, uint16_t value, int error)
{
    xxemul_dos_set_ax(emulator, value);
    if (error) {
        emulator->x86.flags |= XXEMUL_DOS_CF;
    } else {
        emulator->x86.flags &= ~XXEMUL_DOS_CF;
    }
}

static xxemul_status xxemul_dos_memory_allocate(xxemul *emulator)
{
    uint16_t requested = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t segment = xxemul_dos_files_mcb_head(emulator);
    uint16_t largest = 0u;
    uint16_t chosen_segment = 0u;
    uint16_t chosen_size = 0u;
    uint16_t strategy = xxemul_dos_files_allocation_strategy(emulator);
    uint16_t next;

    if ((strategy & 0x40u) != 0u) {
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 0u);
        xxemul_dos_result(emulator, 8u, 1);
        return XXEMUL_STATUS_OK;
    }
    strategy &= 3u;

    while (xxemul_dos_mcb_next(emulator, segment, &next)) {
        uint8_t *mcb = xxemul_dos_mcb(emulator, segment);
        uint16_t size = xxemul_dos_read_word(mcb + 3u);

        if (xxemul_dos_read_word(mcb + 1u) == 0u) {
            while (mcb[0] == 'M') {
                uint8_t *following = xxemul_dos_mcb(emulator, next);
                uint16_t following_next;

                if (following == NULL || !xxemul_dos_mcb_next(emulator, next, &following_next) || xxemul_dos_read_word(following + 1u) != 0u) {
                    break;
                }
                size = (uint16_t)(size + 1u + xxemul_dos_read_word(following + 3u));
                mcb[0] = following[0];
                xxemul_dos_write_word(mcb + 3u, size);
                next = following_next;
            }
            if (size > largest) {
                largest = size;
            }
            /* DOS permits BX=0: the allocation still reserves its MCB.
             * DPMI clients use this when the host needs no private data. */
            if (size >= requested) {
                if (strategy == 0u) {
                    chosen_segment = segment;
                    chosen_size = size;
                    break;
                }
                if (chosen_segment == 0u || strategy == 2u || size < chosen_size) {
                    chosen_segment = segment;
                    chosen_size = size;
                }
            }
        }
        if (mcb[0] == 'Z') {
            break;
        }
        segment = next;
    }
    if (chosen_segment != 0u) {
        uint8_t *mcb = xxemul_dos_mcb(emulator, chosen_segment);

        if (strategy == 2u && chosen_size > requested) {
            uint16_t high_segment = (uint16_t)(chosen_segment + chosen_size - requested);
            uint8_t *high_mcb = xxemul_dos_mcb(emulator, high_segment);

            high_mcb[0] = mcb[0];
            xxemul_dos_write_word(high_mcb + 1u, emulator->psp_segment);
            xxemul_dos_write_word(high_mcb + 3u, requested);
            mcb[0] = 'M';
            xxemul_dos_write_word(mcb + 3u, (uint16_t)(chosen_size - requested - 1u));
            chosen_segment = high_segment;
        } else {
            if (chosen_size > requested + 1u) {
                uint16_t split = (uint16_t)(chosen_segment + requested + 1u);
                uint8_t *free_mcb = xxemul_dos_mcb(emulator, split);

                free_mcb[0] = mcb[0];
                xxemul_dos_write_word(free_mcb + 1u, 0u);
                xxemul_dos_write_word(free_mcb + 3u, (uint16_t)(chosen_size - requested - 1u));
                mcb[0] = 'M';
                xxemul_dos_write_word(mcb + 3u, requested);
            }
            xxemul_dos_write_word(mcb + 1u, emulator->psp_segment);
        }
        xxemul_dos_result(emulator, (uint16_t)(chosen_segment + 1u), 0);
        return XXEMUL_STATUS_OK;
    }
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, largest);
    xxemul_dos_result(emulator, 8u, 1);
    return XXEMUL_STATUS_OK;
}

static uint8_t *xxemul_dos_find_mcb(xxemul *emulator, uint16_t block)
{
    uint16_t segment = xxemul_dos_files_mcb_head(emulator);
    uint16_t next;

    if (block <= XXEMUL_DOS_MCB_START) {
        return NULL;
    }
    while (xxemul_dos_mcb_next(emulator, segment, &next)) {
        uint8_t *mcb = xxemul_dos_mcb(emulator, segment);
        if ((uint16_t)(segment + 1u) == block) {
            return mcb;
        }
        if (mcb[0] == 'Z') {
            break;
        }
        segment = next;
    }
    return NULL;
}

static xxemul_status xxemul_dos_memory_free(xxemul *emulator)
{
    uint8_t *mcb = xxemul_dos_find_mcb(emulator, emulator->x86.segment[XXEMUL_X86_ES]);

    if (mcb == NULL || emulator->x86.segment[XXEMUL_X86_ES] == emulator->psp_segment ||
        xxemul_dos_read_word(mcb + 1u) != emulator->psp_segment) {
        xxemul_dos_result(emulator, 9u, 1);
        return XXEMUL_STATUS_OK;
    }
    xxemul_dos_write_word(mcb + 1u, 0u);
    xxemul_dos_result(emulator, 0u, 0);
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_dos_memory_resize(xxemul *emulator)
{
    uint16_t block = emulator->x86.segment[XXEMUL_X86_ES];
    uint16_t requested = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint8_t *mcb = xxemul_dos_find_mcb(emulator, block);
    uint16_t size;
    uint16_t possible;
    uint8_t final_type;
    uint16_t segment;
    uint16_t next;

    if (mcb == NULL) {
        xxemul_dos_result(emulator, 9u, 1);
        return XXEMUL_STATUS_OK;
    }
    uint16_t owner = xxemul_dos_read_word(mcb + 1u);
    if (owner != 0u && owner != emulator->psp_segment) {
        xxemul_dos_result(emulator, 9u, 1);
        return XXEMUL_STATUS_OK;
    }
    segment = (uint16_t)(block - 1u);
    size = xxemul_dos_read_word(mcb + 3u);
    possible = size;
    final_type = mcb[0];
    next = (uint16_t)(segment + size + 1u);
    while (requested > possible && final_type == 'M') {
        uint8_t *following = xxemul_dos_mcb(emulator, next);
        uint16_t following_next;

        if (following == NULL || !xxemul_dos_mcb_next(emulator, next, &following_next) || xxemul_dos_read_word(following + 1u) != 0u) {
            break;
        }
        possible = (uint16_t)(possible + 1u + xxemul_dos_read_word(following + 3u));
        final_type = following[0];
        next = following_next;
    }
    if (requested > possible) {
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, possible);
        xxemul_dos_result(emulator, 8u, 1);
        return XXEMUL_STATUS_OK;
    }
    size = possible;
    mcb[0] = final_type;
    /* DOS SETBLOCK can claim a free arena entry, just like allocation. */
    xxemul_dos_write_word(mcb + 1u, emulator->psp_segment);
    xxemul_dos_write_word(mcb + 3u, size);
    if (size > requested + 1u) {
        uint16_t split = (uint16_t)(segment + requested + 1u);
        uint8_t *free_mcb = xxemul_dos_mcb(emulator, split);

        free_mcb[0] = mcb[0];
        xxemul_dos_write_word(free_mcb + 1u, 0u);
        xxemul_dos_write_word(free_mcb + 3u, (uint16_t)(size - requested - 1u));
        mcb[0] = 'M';
        xxemul_dos_write_word(mcb + 3u, requested);
    }
    /* DOS sets the PSP memory-top word (PSP:2) only when it loads a program, never on AH=4Ah:
     * DOS extenders (DOS/32A) shrink their block first and then read PSP:2 to find free memory.
     * AX returns the block's segment: the BRUN45 loader uses it as its load address. */
    xxemul_dos_result(emulator, emulator->x86.segment[XXEMUL_X86_ES], 0);
    return XXEMUL_STATUS_OK;
}

static uint8_t xxemul_dos_ah(const xxemul *emulator)
{
    return (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RAX] >> 8);
}

static void xxemul_dos_set_ax(xxemul *emulator, uint16_t value)
{
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, value);
}

static xxemul_status xxemul_dos_output_string(xxemul *emulator)
{
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint32_t count;

    for (count = 0u; count < 0x10000u; ++count, ++offset) {
        uint8_t character = emulator->region_data[xxemul_dos_guest_address(emulator, segment, offset)];
        if (character == '$') {
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | '$';
            return XXEMUL_STATUS_OK;
        }
        xxemul_video_putc(emulator, character);
    }
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

/* stream 1 = standard output, 2 = standard error. */
static xxemul_status xxemul_dos_write_handle(xxemul *emulator, uint16_t stream)
{
    uint16_t count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t handle = stream;
    uint32_t index;

    for (index = 0u; index < count; ++index) {
        uint8_t character = emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + index))];
        xxemul_video_putc_stream(emulator, handle, character);
    }
    xxemul_dos_set_ax(emulator, count);
    emulator->x86.flags &= ~XXEMUL_DOS_CF;
    return XXEMUL_STATUS_OK;
}

/* AH=3Fh on CON in cooked mode: one line from the keyboard, echoed, ending CR LF. */
static xxemul_status xxemul_dos_read_console(xxemul *emulator)
{
    uint16_t count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t length = 0u;
    unsigned index;
    int complete = emulator->key_count == 32u;

    if (count == 0u) {
        xxemul_dos_set_ax(emulator, 0u);
        emulator->x86.flags &= ~XXEMUL_DOS_CF;
        return XXEMUL_STATUS_OK;
    }
    for (index = 0u; index < emulator->key_count && !complete; ++index)
        if ((uint8_t)emulator->key_queue[(emulator->key_head + index) % 32u] == '\r') complete = 1;
    if (!complete) return XXEMUL_STATUS_INPUT_REQUIRED;
    while (emulator->key_count) {
        uint8_t character = (uint8_t)emulator->key_queue[emulator->key_head];
        emulator->key_head = (uint8_t)((emulator->key_head + 1u) % 32u);
        --emulator->key_count;
        if (character == '\r') {
            xxemul_video_putc_stream(emulator, 1u, '\r');
            xxemul_video_putc_stream(emulator, 1u, '\n');
            if (length < count) emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + length++))] = '\r';
            if (length < count) emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + length++))] = '\n';
            break;
        }
        if (character == 0u) continue; /* extended keys are not line input */
        if (character == 8u) {
            if (length) {
                --length;
                xxemul_video_putc_stream(emulator, 1u, 8u);
                xxemul_video_putc_stream(emulator, 1u, ' ');
                xxemul_video_putc_stream(emulator, 1u, 8u);
            }
            continue;
        }
        if (length + 2u > count) continue; /* DOS keeps room for CR LF and drops the rest */
        xxemul_video_putc_stream(emulator, 1u, character);
        emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + length++))] = character;
    }
    xxemul_dos_set_ax(emulator, length);
    emulator->x86.flags &= ~XXEMUL_DOS_CF;
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_dos_read_key(xxemul *emulator, int echo)
{
    uint8_t character;
    if (emulator->dos_pending_scan) {
        character = emulator->dos_pending_scan;
        emulator->dos_pending_scan = 0u;
    } else {
        uint16_t key;
        if (!emulator->key_count) return XXEMUL_STATUS_INPUT_REQUIRED;
        key = emulator->key_queue[emulator->key_head];
        emulator->key_head = (uint8_t)((emulator->key_head + 1u) % 32u);
        --emulator->key_count;
        character = (uint8_t)key;
        /* DOS character reads return an extended keystroke as NUL, then its scan code. */
        if (!character) emulator->dos_pending_scan = (uint8_t)(key >> 8u);
        if (echo && character) xxemul_video_putc(emulator, character);
    }
    emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | character;
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_dos_truename(xxemul *emulator)
{
    uint16_t input_segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t input_offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI];
    uint16_t output_segment = emulator->x86.segment[XXEMUL_X86_ES];
    uint16_t output_offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI];
    uint8_t source[XXEMUL_DOS_TRUENAME_SIZE];
    uint8_t result[XXEMUL_DOS_TRUENAME_SIZE];
    uint8_t probe;
    size_t source_size;
    size_t result_size;
    size_t index;
    uint16_t error;

    for (source_size = 0u; source_size < sizeof(source); ++source_size) {
        uint32_t address = xxemul_dos_guest_address(emulator, input_segment, (uint16_t)(input_offset + source_size));

        if (xxemul_read_memory(emulator, address, &source[source_size], 1u) != XXEMUL_STATUS_OK) {
            xxemul_dos_result(emulator, 3u, 1);
            return XXEMUL_STATUS_OK;
        }
        if (source[source_size] == 0u) break;
    }
    if (source_size == sizeof(source)) {
        xxemul_dos_result(emulator, 3u, 1);
        return XXEMUL_STATUS_OK;
    }
    error = xxemul_dos_files_truename(emulator, (const char *)source, (char *)result, sizeof(result), &result_size);
    if (error != 0u) {
        xxemul_dos_result(emulator, error, 1);
        return XXEMUL_STATUS_OK;
    }
    for (index = 0u; index < result_size; ++index) {
        uint32_t address = xxemul_dos_guest_address(emulator, output_segment, (uint16_t)(output_offset + index));

        if (xxemul_read_memory(emulator, address, &probe, 1u) != XXEMUL_STATUS_OK) {
            xxemul_dos_result(emulator, 3u, 1);
            return XXEMUL_STATUS_OK;
        }
    }
    for (index = 0u; index < result_size; ++index) {
        uint32_t address = xxemul_dos_guest_address(emulator, output_segment, (uint16_t)(output_offset + index));

        if (xxemul_write_memory(emulator, address, result + index, 1u) != XXEMUL_STATUS_OK) {
            xxemul_dos_result(emulator, 3u, 1);
            return XXEMUL_STATUS_OK;
        }
    }
    xxemul_dos_result(emulator, 0u, 0);
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_msdos_interrupt_inner(xxemul *emulator, uint8_t vector)
{
    uint8_t function;
    uint8_t character;
    xxemul_status status;

    if (vector == 0x20u) {
        if (xxemul_dos_files_end_psp(emulator, 0u, &status)) return status;
        if (xxemul_dos_files_return_to_parent(emulator, 0u, &status)) return status;
        emulator->exit_code = 0u;
        emulator->halted = 1;
        return XXEMUL_STATUS_HALTED;
    }
    if (vector == 0x27u) {
        uint16_t paragraphs = (uint16_t)(((uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX] + 15u) / 16u);
        if (xxemul_dos_files_return_resident(emulator, 0u, paragraphs, &status)) return status;
        emulator->exit_code = 0u;
        emulator->halted = 1u;
        return XXEMUL_STATUS_HALTED;
    }
    if (vector == 0x29u) {
        xxemul_video_putc(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]);
        return XXEMUL_STATUS_OK;
    }
    if (vector != 0x21u) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    function = xxemul_dos_ah(emulator);
    switch (function) {
        case 0x00u:
            if (xxemul_dos_files_end_psp(emulator, 0u, &status)) return status;
            if (xxemul_dos_files_return_to_parent(emulator, 0u, &status)) return status;
            emulator->exit_code = 0u;
            emulator->halted = 1;
            return XXEMUL_STATUS_HALTED;
        case 0x4cu:
            if (xxemul_dos_files_end_psp(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX], &status)) return status;
            if (xxemul_dos_files_return_to_parent(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX], &status)) return status;
            emulator->exit_code = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            emulator->halted = 1;
            return XXEMUL_STATUS_HALTED;
        case 0x02u:
            character = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            xxemul_video_putc(emulator, character);
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | character;
            break;
        case 0x06u:
            character = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (character == 0xffu) {
                if (!emulator->key_count && !emulator->dos_pending_scan) {
                    emulator->x86.flags |= UINT64_C(0x40);
                    emulator->x86.gpr[XXEMUL_X86_RAX] &= ~UINT64_C(0xff);
                    return XXEMUL_STATUS_OK;
                }
                status = xxemul_dos_read_key(emulator, 0);
                emulator->x86.flags &= ~UINT64_C(0x40);
                return status;
            }
            xxemul_video_putc(emulator, character);
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | character;
            break;
        case 0x09u:
            status = xxemul_dos_output_string(emulator);
            if (status != XXEMUL_STATUS_OK) {
                return status;
            }
            break;
        case 0x01u:
        case 0x07u:
        case 0x08u:
            status = xxemul_dos_read_key(emulator, function == 0x01u);
            if (status != XXEMUL_STATUS_OK) {
                return status;
            }
            break;
        case 0x0bu: emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | (emulator->key_count || emulator->dos_pending_scan ? 0xffu : 0x00u); break;
        case 0x0cu: {
            uint8_t input_function = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            status = xxemul_dos_flush_input_begin(emulator, input_function);
            if (status != XXEMUL_STATUS_OK) return status;
            if (input_function == 1u || input_function == 6u || input_function == 7u || input_function == 8u || input_function == 0x0au) {
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | ((uint16_t)input_function << 8u);
                status = xxemul_msdos_interrupt(emulator, 0x21u);
                if (status == XXEMUL_STATUS_INPUT_REQUIRED)
                    emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | 0x0c00u | input_function;
                xxemul_dos_flush_input_end(emulator, status);
                return status;
            }
            xxemul_dos_flush_input_end(emulator, XXEMUL_STATUS_OK);
            break;
        }
        case 0x30u: xxemul_dos_set_ax(emulator, 0x0005u); break;
        case 0x2au: {
            struct tm local;
            if (!xxemul_dos_local_time(emulator, &local)) {
                xxemul_dos_result(emulator, 1u, 1);
                return XXEMUL_STATUS_OK;
            }
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | (uint8_t)((uint8_t)local.tm_wday);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, (uint16_t)(local.tm_year + 1900));
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, ((uint16_t)(local.tm_mon + 1) << 8u) | (uint8_t)local.tm_mday);
            break;
        }
        case 0x2cu: {
            const uint8_t *clock = emulator->region_data + 0x46cu;
            uint32_t ticks = (uint32_t)clock[0] | ((uint32_t)clock[1] << 8u) | ((uint32_t)clock[2] << 16u) | ((uint32_t)clock[3] << 24u);
            /* Sub-second comes from the BDA tick fraction either way, so DOS
             * polling loops that watch the hundredths still make progress. */
            uint32_t hundredths = (uint32_t)(((uint64_t)(ticks % 0x1800b0u) * UINT64_C(8640000)) / 0x1800b0u);
            struct tm local;
            if (emulator->clock_mode != XXEMUL_CLOCK_HOST && xxemul_dos_local_time(emulator, &local)) {
                /* A set clock keeps the time-of-day coherent with the date. */
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, ((uint16_t)local.tm_hour << 8u) | (uint8_t)local.tm_min);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, ((uint16_t)local.tm_sec << 8u) | (hundredths % 100u));
            } else {
                /* Default: the free-running tick-of-day shared with INT 1Ah. */
                uint32_t seconds = hundredths / 100u;
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, ((seconds / 3600u) << 8u) | ((seconds / 60u) % 60u));
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, ((seconds % 60u) << 8u) | (hundredths % 100u));
            }
            break;
        }
        case 0x1au:
            emulator->dos_dta_segment = emulator->x86.segment[XXEMUL_X86_DS];
            emulator->dos_dta_offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            emulator->dos_dta_selector = (uint8_t)xxemul_dpmi_client_active(emulator);
            break;
        case 0x25u: {
            uint8_t interrupt = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            /* A DPMI client in protected mode sets its protected-mode vector, as DPMI 0205h does. */
            if (xxemul_dpmi_client_active(emulator)) return xxemul_dpmi_dos_vector(emulator, 1);
            uint8_t *entry = emulator->region_data + (size_t)interrupt * 4u;
            xxemul_dos_write_word(entry, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
            xxemul_dos_write_word(entry + 2u, emulator->x86.segment[XXEMUL_X86_DS]);
            break;
        }
        case 0x0eu:
        case 0x19u:
        case 0x39u:
        case 0x3au:
        case 0x3bu:
        case 0x47u:
        case 0x0fu:
        case 0x10u:
        case 0x13u:
        case 0x14u:
        case 0x15u:
        case 0x16u:
        case 0x21u:
        case 0x22u:
        case 0x23u:
        case 0x24u:
        case 0x27u:
        case 0x28u: return xxemul_dos_files_interrupt(emulator, function);
        case 0x29u: return xxemul_dos_parse_fcb(emulator);
        case 0x2fu:
            if (xxemul_dpmi_client_active(emulator)) {
                /* A selector: the client's own, or a shared alias for a real-mode DTA. */
                uint16_t selector = emulator->dos_dta_selector ? emulator->dos_dta_segment : xxemul_dpmi_segment_selector(emulator, emulator->dos_dta_segment);
                if (!selector || xxemul_x86_load_segment(emulator, XXEMUL_X86_ES, selector) != XXEMUL_STATUS_OK) {
                    xxemul_dos_result(emulator, 8u, 1);
                    return XXEMUL_STATUS_OK;
                }
            } else {
                emulator->x86.segment[XXEMUL_X86_ES] = emulator->dos_dta_segment;
            }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, emulator->dos_dta_offset);
            break;
        case 0x35u: {
            uint8_t interrupt = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            if (xxemul_dpmi_client_active(emulator)) return xxemul_dpmi_dos_vector(emulator, 0);
            const uint8_t *entry = emulator->region_data + (size_t)interrupt * 4u;
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, xxemul_dos_read_word(entry));
            emulator->x86.segment[XXEMUL_X86_ES] = xxemul_dos_read_word(entry + 2u);
            break;
        }
        case 0x37u: {
            /* Switch character and device-name prefix. DOS 5 always answers '/' and "not needed", and ignores
             * the set calls. C libraries build the "/C command" of system() with it. */
            uint8_t subfunction = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            if (subfunction == 0u || subfunction == 2u)
                emulator->x86.gpr[XXEMUL_X86_RDX] = (emulator->x86.gpr[XXEMUL_X86_RDX] & ~UINT64_C(0xff)) | (subfunction ? 0xffu : (uint8_t)'/');
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | (subfunction <= 3u ? 0u : 0xffu);
            break;
        }
        case 0x33u:
            if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] <= 1u) {
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 0u);
            } else {
                xxemul_dos_result(emulator, 1u, 1);
                return XXEMUL_STATUS_OK;
            }
            break;
        case 0x38u: {
            /* Country information; only the United States (code 1) exists here.
             * Programs call the character map address at offset 12h: it is a
             * RETF, which leaves AL as it is. */
            static const uint8_t country[34] = {0, 0, '$', 0, 0, 0, 0, ',', 0, '.', 0, '-', 0, ':', 0, 0, 2, 0,
                                                XXEMUL_DOS_RETF_STUB_OFFSET & 0xffu, XXEMUL_DOS_RETF_STUB_OFFSET >> 8u,
                                                XXEMUL_DOS_ROM_SEGMENT & 0xffu, XXEMUL_DOS_ROM_SEGMENT >> 8u, ',', 0};
            const uint8_t code = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            const uint16_t dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            const uint16_t wanted = code == 0xffu ? (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX] : code;
            uint64_t at;
            if (wanted > 1u) {
                xxemul_dos_result(emulator, 2u, 1);
                return XXEMUL_STATUS_OK;
            }
            if (dx != 0xffffu) { /* DX = FFFFh selects the country. */
                at = xxemul_dos_guest_address(emulator, emulator->x86.segment[XXEMUL_X86_DS], dx);
                if (at + sizeof(country) > emulator->region_size) return XXEMUL_STATUS_ADDRESS_FAULT;
                memcpy(emulator->region_data + at, country, sizeof(country));
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, 1u);
            }
            xxemul_dos_result(emulator, 1u, 0);
            return XXEMUL_STATUS_OK;
        }
        case 0x36u: {
            uint8_t drive = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            uint16_t available;
            uint16_t total;

            if (emulator->volume.total_bytes != 0u) {
                /* A fixed, ample volume. Grow the cluster so the count fits 16 bits. */
                uint32_t bytes_per_cluster = 4096u;
                while (emulator->volume.total_bytes / bytes_per_cluster > 0xfff0u && bytes_per_cluster < 0x8000u)
                    bytes_per_cluster <<= 1u;
                uint64_t t = emulator->volume.total_bytes / bytes_per_cluster;
                uint64_t a = emulator->volume.free_bytes / bytes_per_cluster;
                available = a > 0xffffu ? 0xffffu : (uint16_t)a;
                total = t > 0xffffu ? 0xffffu : (uint16_t)t;
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, available);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 512u);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, total);
                xxemul_dos_result(emulator, (uint16_t)(bytes_per_cluster / 512u), 0);
                return XXEMUL_STATUS_OK;
            }
            if (!xxemul_dos_files_drive_space(emulator, drive, &available, &total)) {
                xxemul_dos_result(emulator, UINT16_MAX, 0);
                return XXEMUL_STATUS_OK;
            }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, available);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 512u);
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, total);
            xxemul_dos_result(emulator, 8u, 0);
            return XXEMUL_STATUS_OK;
        }
        case 0x69u: {
            /* Get/set the disk serial number and volume identity. */
            uint8_t sub = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (sub == 0u) {
                uint8_t info[25];
                size_t i;
                memset(info, ' ', sizeof(info));
                info[0] = 0u; info[1] = 0u; /* info level */
                info[2] = (uint8_t)emulator->volume.serial;
                info[3] = (uint8_t)(emulator->volume.serial >> 8u);
                info[4] = (uint8_t)(emulator->volume.serial >> 16u);
                info[5] = (uint8_t)(emulator->volume.serial >> 24u);
                for (i = 0u; i < 11u && emulator->volume.label[i]; ++i) info[6u + i] = (uint8_t)emulator->volume.label[i];
                for (i = 0u; i < 8u && emulator->volume.filesystem[i]; ++i) info[17u + i] = (uint8_t)emulator->volume.filesystem[i];
                if (xxemul_x86_dos_write_segment(emulator, XXEMUL_X86_DS, offset, info, sizeof(info)) != XXEMUL_STATUS_OK) {
                    xxemul_dos_result(emulator, 0x1fu, 1);
                    return XXEMUL_STATUS_OK;
                }
                emulator->x86.flags &= ~UINT64_C(1);
                return XXEMUL_STATUS_OK;
            }
            if (sub == 1u) {
                uint8_t info[6];
                if (xxemul_x86_dos_read_segment(emulator, XXEMUL_X86_DS, offset, info, sizeof(info)) == XXEMUL_STATUS_OK) {
                    emulator->volume.serial = (uint32_t)info[2] | ((uint32_t)info[3] << 8u) |
                                              ((uint32_t)info[4] << 16u) | ((uint32_t)info[5] << 24u);
                }
                emulator->x86.flags &= ~UINT64_C(1);
                return XXEMUL_STATUS_OK;
            }
            xxemul_dos_result(emulator, 1u, 1);
            return XXEMUL_STATUS_OK;
        }
        case 0x26u:
        case 0x55u:
        case 0x44u:
        case 0x45u:
        case 0x46u: return xxemul_dos_files_interrupt(emulator, function);
        case 0x48u: return xxemul_dos_memory_allocate(emulator);
        case 0x58u:
            if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] == 0u) {
                xxemul_dos_result(emulator, xxemul_dos_files_allocation_strategy(emulator), 0);
            } else if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] == 1u &&
                       xxemul_dos_files_set_allocation_strategy(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX])) {
                xxemul_dos_result(emulator, 0u, 0);
            } else if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] == 2u) {
                xxemul_dos_result(emulator, 0x5800u, 0);
            } else {
                xxemul_dos_result(emulator, 1u, 1);
            }
            return XXEMUL_STATUS_OK;
        case 0x60u: return xxemul_dos_truename(emulator);
        case 0x49u: return xxemul_dos_memory_free(emulator);
        case 0x4au: return xxemul_dos_memory_resize(emulator);
        case 0x3cu:
        case 0x3du:
        case 0x3eu:
        case 0x41u:
        case 0x42u:
        case 0x43u:
        case 0x4eu:
        case 0x4fu:
        case 0x57u:
        case 0x5au:
        case 0x5bu:
        case 0x67u:
        case 0x6cu: return xxemul_dos_files_interrupt(emulator, function);
        case 0x3fu:
        case 0x40u: {
            /* Standard devices: CON (0..2), AUX (3), PRN (4); anything else is a file. */
            int standard = xxemul_dos_files_standard(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX]);
            if (standard < 0) return xxemul_dos_files_interrupt(emulator, function);
            if (function == 0x40u) {
                if (standard <= 2) return xxemul_dos_write_handle(emulator, standard == 2 ? 2u : 1u);
                /* STDAUX (3) -> serial echo, STDPRN (4) -> parallel echo; discarded otherwise. */
                xxemul_dos_echo_device_write(emulator, standard == 3);
                xxemul_dos_set_ax(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX]);
                emulator->x86.flags &= ~XXEMUL_DOS_CF;
                return XXEMUL_STATUS_OK;
            }
            if (standard <= 2) return xxemul_dos_read_console(emulator);
            xxemul_dos_set_ax(emulator, 0u);
            emulator->x86.flags &= ~XXEMUL_DOS_CF;
            return XXEMUL_STATUS_OK;
        }
        case 0x50u:
            /* A DPMI client passes the PSP as a selector. */
            if (xxemul_dpmi_client_active(emulator)) {
                uint16_t segment;
                if (xxemul_dpmi_selector_segment(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX], &segment)) emulator->psp_segment = segment;
                break;
            }
            emulator->psp_segment = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            break;
        case 0x52u: {
            uint16_t segment;
            uint16_t offset;

            if (!xxemul_dos_files_list_of_lists(emulator, &segment, &offset)) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (xxemul_dpmi_client_active(emulator)) {
                uint16_t selector = xxemul_dpmi_segment_selector(emulator, segment);
                if (!selector || xxemul_x86_load_segment(emulator, XXEMUL_X86_ES, selector) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            } else {
                emulator->x86.segment[XXEMUL_X86_ES] = segment;
            }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, offset);
            break;
        }
        case 0x51u:
        case 0x62u:
            /* DPMI 0.9: in protected mode the PSP comes back as a selector. */
            if (xxemul_dpmi_client_active(emulator)) {
                uint16_t selector = xxemul_dpmi_segment_selector(emulator, emulator->psp_segment);
                if (selector) {
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, selector);
                    break;
                }
            }
            xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, emulator->psp_segment);
            break;
        case 0x0au: {
            status = xxemul_dos_buffered_input(emulator);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case 0x31u:
            if (xxemul_dos_files_return_resident(emulator, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX],
                                                (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX], &status)) return status;
            emulator->exit_code = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            emulator->halted = 1;
            return XXEMUL_STATUS_HALTED;
        case 0x4du:
            /* Get return code of subprogram */
            xxemul_dos_set_ax(emulator, xxemul_dos_files_child_status(emulator));
            emulator->x86.flags &= ~XXEMUL_DOS_CF;
            return XXEMUL_STATUS_OK;
        case 0x4bu: return xxemul_dos_files_exec(emulator);
        case 0x54u:
            /* Get verify flag */
            emulator->x86.gpr[XXEMUL_X86_RAX] &= ~UINT64_C(0xff);
            break;
        case 0x56u:
            /* Rename file */
            return xxemul_dos_files_interrupt(emulator, function);
        case 0x71u: xxemul_dos_result(emulator, 0x7100u, 1); return XXEMUL_STATUS_OK;
        default:
            /* Unknown DOS function: return CF=1, AX=1 (invalid function). */
            xxemul_dos_result(emulator, 1u, 1);
            return XXEMUL_STATUS_OK;
    }
    emulator->x86.flags &= ~XXEMUL_DOS_CF;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_msdos_interrupt(xxemul *emulator, uint8_t vector)
{
    /* XXEMUL_DOS_TRACE=1 prints every INT 21h call and its result on stderr. */
    static int trace = -1;
    uint16_t ax = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX], bx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t cx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX], dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    xxemul_status status;
    if (trace < 0) trace = getenv("XXEMUL_DOS_TRACE") != NULL;
    if (vector == 0x21u) emulator->dos_program_renamable = 0;
    if (vector == 0x21u && !(emulator->dos_cr0 & 1u) && !emulator->dos_dpmi_real_call) xxemul_dos_files_note_call(emulator);
    if (trace && vector == 0x21u) {
        unsigned function = ax >> 8u;
        /* The name of calls that take an ASCIIZ path at DS:DX (DS:SI for 6Ch). */
        if (function == 0x39u || function == 0x3au || function == 0x3bu || function == 0x3cu || function == 0x3du || function == 0x41u ||
            function == 0x43u || function == 0x4bu || function == 0x4eu || function == 0x5au || function == 0x5bu || function == 0x6cu) {
            uint64_t at = (uint64_t)emulator->dos_segments[XXEMUL_X86_DS].base + (function == 0x6cu ? (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI] : dx);
            char name[96];
            size_t n = 0u;
            while (n + 1u < sizeof(name) && at + n < emulator->region_size && emulator->region_data[at + n]) {
                uint8_t c = emulator->region_data[at + n];
                name[n++] = (char)(c >= 32u && c < 127u ? c : '?');
            }
            name[n] = 0;
            fprintf(stderr, "[dos] name \"%s\"\n", name);
        }
        if (function == 0x52u || function == 0x49u || getenv("XXEMUL_DOS_TRACE_MCB")) {
            /* The memory chain as programs see it from the List of Lists. */
            uint16_t mcb = xxemul_dos_files_mcb_head(emulator);
            unsigned guard = 0u;
            fprintf(stderr, "[dos] mcb head word %04x:", (unsigned)(emulator->region_data[0x7200] | (emulator->region_data[0x7201] << 8)));
            while (guard++ < 64u && ((uint32_t)mcb << 4u) + 16u <= emulator->region_size) {
                const uint8_t *m = emulator->region_data + ((uint32_t)mcb << 4u);
                fprintf(stderr, " %04x:%c/%04x/%04x", mcb, m[0] >= 32u && m[0] < 127u ? m[0] : '?', (unsigned)(m[1] | (m[2] << 8)), (unsigned)(m[3] | (m[4] << 8)));
                if (m[0] != 'M') break;
                mcb = (uint16_t)(mcb + 1u + (m[3] | (m[4] << 8)));
            }
            fprintf(stderr, "\n");
        }
    }
    {
        uint16_t saved[6];
        memcpy(saved, emulator->x86.segment, sizeof(saved));
        status = xxemul_msdos_interrupt_inner(emulator, vector);
        xxemul_dos_refresh_segments(emulator, saved);
    }
    if (trace && vector == 0x21u)
        fprintf(stderr, "[dos] int21 ax=%04x bx=%04x cx=%04x dx=%04x ds=%04x es=%04x -> ax=%04x bx=%04x cf=%u status=%d\n", ax, bx, cx, dx,
                (unsigned)emulator->x86.segment[XXEMUL_X86_DS], (unsigned)emulator->x86.segment[XXEMUL_X86_ES],
                (unsigned)(emulator->x86.gpr[XXEMUL_X86_RAX] & 0xffffu), (unsigned)(emulator->x86.gpr[XXEMUL_X86_RBX] & 0xffffu),
                (unsigned)(emulator->x86.flags & 1u), (int)status);
    return status;
}
