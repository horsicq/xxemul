/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#if XXEMUL_ENABLE_WINDOWS
#include "platforms/windows/xxemul_windows.h"
#endif
#include "platforms/windows/xxemul_windows_context.h"
#if XXEMUL_ENABLE_ELF
#include "platforms/linux/xxemul_linux.h"
#endif
#if XXEMUL_ENABLE_DARWIN
#include "platforms/darwin/xxemul_darwin.h"
#endif
#if XXEMUL_ENABLE_OS2
#include "platforms/os2/xxemul_os2.h"
#endif
#if XXEMUL_ENABLE_WIN16
#include "platforms/win16/xxemul_win16.h"
#endif

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define XXEMUL_X86_FLAG_CF (UINT64_C(1) << 0)
#define XXEMUL_X86_FLAG_PF (UINT64_C(1) << 2)
#define XXEMUL_X86_FLAG_AF (UINT64_C(1) << 4)
#define XXEMUL_X86_FLAG_ZF (UINT64_C(1) << 6)
#define XXEMUL_X86_FLAG_SF (UINT64_C(1) << 7)
#define XXEMUL_X86_FLAG_TF (UINT64_C(1) << 8)
#define XXEMUL_X86_FLAG_OF (UINT64_C(1) << 11)
#define XXEMUL_X86_FLAG_IF (UINT64_C(1) << 9)
#define XXEMUL_X86_FLAG_DF (UINT64_C(1) << 10)
#define XXEMUL_X86_FLAG_NT (UINT64_C(1) << 14)
#define XXEMUL_X86_FLAG_RF (UINT64_C(1) << 16)
#define XXEMUL_X86_FLAG_VM (UINT64_C(1) << 17)

#define XXEMUL_X86_DECODE_CACHE_SIZE 16384u

static const uint8_t xxemul_x86_aes_sbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static uint8_t xxemul_x86_aes_xtime(uint8_t value)
{
    return (uint8_t)((value << 1u) ^ ((value & 0x80u) ? 0x1bu : 0u));
}

static void xxemul_x86_aes_round(const uint8_t state[16], const uint8_t key[16], int last, uint8_t result[16])
{
    unsigned column, row;
    for (column = 0u; column < 4u; ++column) {
        uint8_t shifted[4];
        for (row = 0u; row < 4u; ++row)
            shifted[row] = xxemul_x86_aes_sbox[state[4u * ((column + row) & 3u) + row]];
        if (!last) {
            uint8_t sum = shifted[0] ^ shifted[1] ^ shifted[2] ^ shifted[3];
            uint8_t first = shifted[0];
            for (row = 0u; row < 3u; ++row)
                shifted[row] ^= sum ^ xxemul_x86_aes_xtime(shifted[row] ^ shifted[row + 1u]);
            shifted[3] ^= sum ^ xxemul_x86_aes_xtime(shifted[3] ^ first);
        }
        for (row = 0u; row < 4u; ++row)
            result[4u * column + row] = shifted[row] ^ key[4u * column + row];
    }
}

/* An instruction translated for xxemul_x86_run_fast(); kind 0 means none. */
typedef struct xxemul_x86_fast_operation {
    uint8_t kind, length, size, source_size;
    uint8_t destination, destination_shift, source, source_shift;
    uint8_t memory, base, index, scale;
    uint8_t condition;
    uint8_t segment, address_size, stack_size; /* DOS guests */
    uint64_t displacement;
    uint64_t immediate; /* or the branch target */
} xxemul_x86_fast_operation;

/* Dropped whenever the CPU model or the decode flags change. */
struct xxemul_x86_decode_cache_entry {
    uint64_t ip;
    uint64_t fetch_address;
    xxemul_mode mode;
    uint8_t code[15];
    uint8_t available;
    uint8_t valid;
    uint8_t plain; /* xxemul_x86_plain_instruction() */
    uint8_t compared; /* how many bytes of code decide whether the entry still fits */
    xxemul_x86_fast_operation fast;
    cdisasm_x86_instruction instruction;
};

#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16 || XXEMUL_ENABLE_OS2 || XXEMUL_ENABLE_DARWIN
/* Instructions that follow each other, for xxemul_x86_run_fast() and its DOS counterpart. */
#define XXEMUL_X86_BLOCKS 4096u
#define XXEMUL_X86_BLOCK_OPERATIONS 16u
typedef struct xxemul_x86_block {
    uint64_t ip;
    uint64_t fetch_address;
    xxemul_mode mode;
    uint8_t count;    /* 0: never built */
    uint8_t complete; /* it cannot become longer */
    uint8_t length;   /* of the instructions */
    uint8_t start;    /* of the last instruction */
    uint8_t compared; /* bytes of code that must be the same */
    uint8_t code[XXEMUL_X86_BLOCK_OPERATIONS * 15u];
    xxemul_x86_fast_operation operation[XXEMUL_X86_BLOCK_OPERATIONS];
} xxemul_x86_block;
/* The blocks lie behind the decode cache, and are dropped with it. */
#define XXEMUL_X86_DECODE_CACHE_BYTES (XXEMUL_X86_DECODE_CACHE_SIZE * sizeof(xxemul_x86_decode_cache_entry) + XXEMUL_X86_BLOCKS * sizeof(xxemul_x86_block))
#else
#define XXEMUL_X86_DECODE_CACHE_BYTES (XXEMUL_X86_DECODE_CACHE_SIZE * sizeof(xxemul_x86_decode_cache_entry))
#endif

typedef struct xxemul_x86_register_view {
    uint8_t index;
    uint8_t size;
    uint8_t shift;
    uint8_t is_ip;
    uint8_t is_segment;
} xxemul_x86_register_view;

static uint8_t xxemul_x86_mode_size(const xxemul *emulator)
{
    if (emulator->mode == XXEMUL_MODE_X86_16) {
        return 2u;
    }
    if (emulator->mode == XXEMUL_MODE_X86_32) {
        return 4u;
    }
    return 8u;
}

static uint64_t xxemul_x86_address_mask(const xxemul *emulator)
{
    return xxemul_mask_for_size(xxemul_x86_mode_size(emulator));
}

static uint64_t xxemul_x86_operand_address_mask(const xxemul *emulator, const cdisasm_x86_instruction *instruction)
{
    uint8_t size = xxemul_x86_mode_size(emulator);
    if ((instruction->opcode_flags & CDISASM_PREFIX_ADDRESS_SIZE) != 0u) size = size == 2u ? 4u : size == 4u ? 2u : 4u;
    return xxemul_mask_for_size(size);
}

static cdisasm_x86_mode xxemul_x86_cdisasm_mode(const xxemul *emulator)
{
    if (emulator->mode == XXEMUL_MODE_X86_16) {
        return CDISASM_X86_MODE_16;
    }
    if (emulator->mode == XXEMUL_MODE_X86_32) {
        return CDISASM_X86_MODE_32;
    }
    return CDISASM_X86_MODE_64;
}

static uint64_t xxemul_x86_stack_mask(const xxemul *emulator)
{
    if ((emulator->dos_mode || emulator->x86_segmented) && emulator->dos_segments[XXEMUL_X86_SS].valid) {
        return (emulator->dos_segments[XXEMUL_X86_SS].flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    }
    return xxemul_x86_address_mask(emulator);
}

static int xxemul_x86_dos_segment_contains(const xxemul_x86_segment_cache *segment, uint64_t offset, size_t size)
{
    uint64_t upper = segment->limit;

    if (size == 0u || segment->access == 0u) return 0;
    /* For expand-down data, the descriptor limit is the last invalid
     * offset below the segment and D/B selects its upper bound. */
    if ((segment->access & 0x1cu) == 0x14u) {
        if (offset <= upper) return 0;
        upper = (segment->flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    }
    return offset <= upper && size - 1u <= upper - offset;
}

static xxemul_status xxemul_x86_dos_address(const xxemul *emulator, uint8_t segment_index, uint64_t offset, uint8_t size, uint64_t *address)
{
    const xxemul_x86_segment_cache *segment = &emulator->dos_segments[segment_index];
    uint64_t base;
    uint64_t linear;

    if (segment->valid) {
        base = segment->base;
        if (!xxemul_x86_dos_segment_contains(segment, offset, size)) {
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    } else {
        if (emulator->x86_segmented) return XXEMUL_STATUS_ADDRESS_FAULT;
        base = (uint32_t)emulator->x86.segment[segment_index] << 4u;
        if (size == 0u) {
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        offset &= (emulator->mode == XXEMUL_MODE_X86_16 ? 0xffffu : 0xffffffffu);
    }
    linear = base + offset;
    *address = (uint32_t)linear;
    return XXEMUL_STATUS_OK;
}

static uint32_t xxemul_x86_dos_a20(const xxemul *emulator, uint32_t physical)
{
    return (emulator->dos_port_92 & 2u) != 0u ? physical : physical & ~UINT32_C(0x100000);
}

/* Access flag OR-ed into the "writing" argument of the guest-memory helpers:
 * an implicit system access (descriptor tables, IDT, TSS, a privileged
 * interrupt frame) is a supervisor access whatever the current CPL is. */
#define XXEMUL_X86_ACCESS_SYSTEM 2

static xxemul_status xxemul_x86_dos_translate(xxemul *emulator, uint32_t linear, int writing, uint32_t *physical, uint32_t *page_fault_error)
{
    uint64_t pde_address;
    uint64_t pte_address;
    uint64_t entry;
    uint32_t pde;
    uint32_t pte;
    int user = (writing & XXEMUL_X86_ACCESS_SYSTEM) == 0 && (emulator->dos_cr0 & 1u) != 0u && (emulator->x86.segment[XXEMUL_X86_CS] & 3u) == 3u;
    xxemul_status status;

    writing &= 1;

    if ((emulator->dos_cr0 & UINT32_C(0x80000000)) == 0u) {
        *physical = xxemul_x86_dos_a20(emulator, linear);
        return XXEMUL_STATUS_OK;
    }
    pde_address = xxemul_x86_dos_a20(emulator, (emulator->dos_cr3 & UINT32_C(0xfffff000)) + ((linear >> 22u) * 4u));
    status = xxemul_load_integer(emulator, pde_address, 4u, &entry);
    if (status != XXEMUL_STATUS_OK) goto fault;
    pde = (uint32_t)entry;
    if ((pde & 1u) == 0u) goto not_present;
    if ((pde & 0x80u) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    pte_address = xxemul_x86_dos_a20(emulator, (pde & UINT32_C(0xfffff000)) + (((linear >> 12u) & 0x3ffu) * 4u));
    status = xxemul_load_integer(emulator, pte_address, 4u, &entry);
    if (status != XXEMUL_STATUS_OK) goto fault;
    pte = (uint32_t)entry;
    if ((pte & 1u) == 0u) goto not_present;
    /* User accesses need U/S in both levels and, for writes, R/W in both
     * whatever CR0.WP is. Supervisor writes honour R/W only when WP is set. */
    if (user && (pde & pte & 4u) == 0u) goto protection;
    if (writing && (user || (emulator->dos_cr0 & UINT32_C(0x10000)) != 0u) && ((pde & pte & 2u) == 0u)) goto protection;

    if ((pde & 0x20u) == 0u) {
        status = xxemul_store_integer(emulator, pde_address, 4u, pde | 0x20u);
        if (status != XXEMUL_STATUS_OK) goto fault;
    }
    if ((pte & (writing ? 0x60u : 0x20u)) != (writing ? 0x60u : 0x20u)) {
        status = xxemul_store_integer(emulator, pte_address, 4u, pte | (writing ? 0x60u : 0x20u));
        if (status != XXEMUL_STATUS_OK) goto fault;
    }
    *physical = xxemul_x86_dos_a20(emulator, (pte & UINT32_C(0xfffff000)) | (linear & 0xfffu));
    return XXEMUL_STATUS_OK;

not_present:
    emulator->dos_pending_page_fault_error = (writing ? 2u : 0u) | (user ? 4u : 0u);
    if (page_fault_error != NULL) *page_fault_error = emulator->dos_pending_page_fault_error;
    goto fault;
protection:
    emulator->dos_pending_page_fault_error = 1u | (writing ? 2u : 0u) | (user ? 4u : 0u);
    if (page_fault_error != NULL) *page_fault_error = emulator->dos_pending_page_fault_error;
fault:
    emulator->dos_cr2 = linear;
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

/* A Win16 process has no paging and no video memory: linear addresses index its region. */
static uint8_t *xxemul_x86_win16_memory(xxemul *emulator, uint64_t address, size_t size)
{
    if (!emulator->win16 || emulator->region_address != 0u || (emulator->dos_cr0 & UINT32_C(0x80000000)) != 0u ||
        emulator->vga_planar || address > emulator->region_size || size > emulator->region_size - address) return NULL;
    return emulator->region_data + (size_t)address;
}

static xxemul_status xxemul_x86_guest_memory_tracked(xxemul *emulator, uint64_t address, void *buffer, size_t size, int writing, uint32_t *page_fault_error)
{
#if XXEMUL_ENABLE_MSDOS
    size_t done = 0u;
    int system_access = writing & XXEMUL_X86_ACCESS_SYSTEM;
#endif

    writing &= 1;
    if (page_fault_error != NULL) *page_fault_error = UINT32_MAX;
    if (emulator->memory_hook != NULL && emulator->in_step && !emulator->x86_fetching && size != 0u) {
        emulator->memory_hook(emulator->memory_hook_context, address, size, writing);
    }
#if XXEMUL_ENABLE_MSDOS
    if (!emulator->dos_mode) {
        return writing ? xxemul_write_memory(emulator, address, buffer, size) : xxemul_read_memory(emulator, address, buffer, size);
    }
    uint8_t *direct = xxemul_x86_win16_memory(emulator, address, size);
    if (direct) {
        if (writing) memcpy(direct, buffer, size);
        else memcpy(buffer, direct, size);
        return XXEMUL_STATUS_OK;
    }
    /* A same-page conventional-memory access needs only A20 translation. */
    if (size != 0u && size <= 0x1000u - (address & 0xfffu) && emulator->region_address == 0u &&
        (emulator->dos_cr0 & UINT32_C(0x80000000)) == 0u && !emulator->windows && !emulator->linux_process) {
        uint32_t physical = xxemul_x86_dos_a20(emulator, (uint32_t)address);
        if ((uint64_t)physical + size <= emulator->region_size &&
            (!emulator->vga_planar || physical < 0xa0000u || physical >= 0xb0000u)) {
            direct = emulator->region_data + physical;
            if (writing) xxemul_copy_small(direct, buffer, size);
            else xxemul_copy_small(buffer, direct, size);
            return XXEMUL_STATUS_OK;
        }
    }
    if (writing && size != 0u && ((uint32_t)address >> 12u) != ((uint32_t)(address + size - 1u) >> 12u)) {
        size_t checked = 0u;

        while (checked < size) {
            uint32_t linear = (uint32_t)(address + checked);
            uint32_t physical;
            uint8_t probe;
            size_t chunk = 0x1000u - (linear & 0xfffu);
            xxemul_status status;

            if (chunk > size - checked) chunk = size - checked;
            status = xxemul_x86_dos_translate(emulator, linear, 1 | system_access, &physical, page_fault_error);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_read_memory(emulator, physical, &probe, 1u);
            if (status == XXEMUL_STATUS_OK) status = xxemul_read_memory(emulator, (uint64_t)physical + chunk - 1u, &probe, 1u);
            if (status != XXEMUL_STATUS_OK) {
                emulator->dos_cr2 = linear;
                return status;
            }
            checked += chunk;
        }
    }
    while (done < size) {
        uint32_t linear = (uint32_t)(address + done);
        uint32_t physical;
        size_t chunk = 0x1000u - (linear & 0xfffu);
        xxemul_status status;

        if (chunk > size - done) chunk = size - done;
        status = xxemul_x86_dos_translate(emulator, linear, writing | system_access, &physical, page_fault_error);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!emulator->vga_planar || !xxemul_vga_planar_transfer(emulator, physical, (uint8_t *)buffer + done, chunk, writing)) {
            status = writing ? xxemul_write_memory(emulator, physical, (const uint8_t *)buffer + done, chunk)
                             : xxemul_read_memory(emulator, physical, (uint8_t *)buffer + done, chunk);
        }
        if (status != XXEMUL_STATUS_OK) {
            emulator->dos_cr2 = linear;
            return status;
        }
        done += chunk;
    }
    return XXEMUL_STATUS_OK;
#else
    return writing ? xxemul_write_memory(emulator, address, buffer, size) : xxemul_read_memory(emulator, address, buffer, size);
#endif
}

static xxemul_status xxemul_x86_guest_memory(xxemul *emulator, uint64_t address, void *buffer, size_t size, int writing)
{
    return xxemul_x86_guest_memory_tracked(emulator, address, buffer, size, writing, NULL);
}

#if XXEMUL_ENABLE_MSDOS
xxemul_status xxemul_x86_dos_read_segment(xxemul *emulator, uint8_t segment, uint32_t offset, void *buffer, uint8_t size)
{
    uint64_t address;
    xxemul_status status = xxemul_x86_dos_address(emulator, segment, offset, size, &address);
    return status == XXEMUL_STATUS_OK ? xxemul_x86_guest_memory(emulator, address, buffer, size, 0) : status;
}
xxemul_status xxemul_x86_dos_write_segment(xxemul *emulator, uint8_t segment, uint32_t offset, const void *buffer, uint8_t size)
{
    uint64_t address;
    xxemul_status status = xxemul_x86_dos_address(emulator, segment, offset, size, &address);
    return status == XXEMUL_STATUS_OK ? xxemul_x86_guest_memory(emulator, address, (void *)buffer, size, 1) : status;
}
#endif

static xxemul_status xxemul_x86_guest_load_integer_tracked(xxemul *emulator, uint64_t address, uint8_t size, uint64_t *value, uint32_t *page_fault_error)
{
    uint64_t result = 0u;
    xxemul_status status;

    if (size == 0u || size > sizeof(result) || value == NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_LITTLE_ENDIAN_HOST
    status = xxemul_x86_guest_memory_tracked(emulator, address, &result, size, 0, page_fault_error);
    if (status != XXEMUL_STATUS_OK) return status;
#else
    uint8_t bytes[8];
    status = xxemul_x86_guest_memory_tracked(emulator, address, bytes, size, 0, page_fault_error);
    if (status != XXEMUL_STATUS_OK) return status;
    for (uint8_t index = 0u; index < size; ++index) result |= (uint64_t)bytes[index] << (index * 8u);
#endif
    *value = result;
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_guest_load_integer(xxemul *emulator, uint64_t address, uint8_t size, uint64_t *value)
{
    return xxemul_x86_guest_load_integer_tracked(emulator, address, size, value, NULL);
}

static xxemul_status xxemul_x86_guest_store_integer_tracked(xxemul *emulator, uint64_t address, uint8_t size, uint64_t value, uint32_t *page_fault_error)
{
    if (size == 0u || size > sizeof(value)) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if XXEMUL_LITTLE_ENDIAN_HOST
    return xxemul_x86_guest_memory_tracked(emulator, address, &value, size, 1, page_fault_error);
#else
    uint8_t bytes[8];
    for (uint8_t index = 0u; index < size; ++index) bytes[index] = (uint8_t)(value >> (index * 8u));
    return xxemul_x86_guest_memory_tracked(emulator, address, bytes, size, 1, page_fault_error);
#endif
}

static xxemul_status xxemul_x86_guest_store_integer(xxemul *emulator, uint64_t address, uint8_t size, uint64_t value)
{
    return xxemul_x86_guest_store_integer_tracked(emulator, address, size, value, NULL);
}

static uint16_t xxemul_x86_dos_u16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8u));
}

static uint32_t xxemul_x86_dos_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8u) | ((uint32_t)bytes[2] << 16u) | ((uint32_t)bytes[3] << 24u);
}

static void xxemul_x86_dos_put_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8u);
}

static void xxemul_x86_dos_put_u32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8u);
    bytes[2] = (uint8_t)(value >> 16u);
    bytes[3] = (uint8_t)(value >> 24u);
}

static uint32_t xxemul_x86_dos_descriptor_base(const uint8_t *descriptor)
{
    return (uint32_t)descriptor[2] | ((uint32_t)descriptor[3] << 8u) | ((uint32_t)descriptor[4] << 16u) | ((uint32_t)descriptor[7] << 24u);
}

static uint32_t xxemul_x86_dos_descriptor_limit(const uint8_t *descriptor)
{
    uint32_t limit = xxemul_x86_dos_u16(descriptor) | (((uint32_t)descriptor[6] & 15u) << 16u);

    return (descriptor[6] & 0x80u) != 0u ? (limit << 12u) | 0xfffu : limit;
}

static xxemul_status xxemul_x86_dos_read_descriptor_tracked(xxemul *emulator, uint16_t selector, uint16_t ldt_selector, uint32_t ldt_base, uint32_t ldt_limit,
                                                            uint8_t descriptor[8], uint32_t *address, uint32_t *page_fault_error)
{
    uint32_t index = selector & ~7u;
    uint32_t base = emulator->dos_gdtr_base;
    uint32_t limit = emulator->dos_gdtr_limit;

    if ((selector & 4u) != 0u) {
        if (ldt_selector == 0u) return XXEMUL_STATUS_ADDRESS_FAULT;
        base = ldt_base;
        limit = ldt_limit;
    }
    if (index > limit || limit - index < 7u || (selector & ~3u) == 0u) return XXEMUL_STATUS_ADDRESS_FAULT;
    *address = base + index;
    return xxemul_x86_guest_memory_tracked(emulator, *address, descriptor, 8u, XXEMUL_X86_ACCESS_SYSTEM, page_fault_error);
}

static xxemul_status xxemul_x86_dos_read_descriptor(xxemul *emulator, uint16_t selector, uint16_t ldt_selector, uint32_t ldt_base, uint32_t ldt_limit,
                                                    uint8_t descriptor[8], uint32_t *address)
{
    return xxemul_x86_dos_read_descriptor_tracked(emulator, selector, ldt_selector, ldt_base, ldt_limit, descriptor, address, NULL);
}

static xxemul_status xxemul_x86_decode_dos_segment(xxemul *emulator, uint8_t segment_index, uint16_t selector, uint16_t ldt_selector, uint32_t ldt_base,
                                                   uint32_t ldt_limit, xxemul_x86_segment_cache *cache)
{
    uint8_t descriptor[8];
    uint32_t address;
    xxemul_status status;

    if ((emulator->dos_cr0 & 1u) == 0u) {
        cache->base = (uint32_t)selector << 4u;
        cache->limit = UINT16_MAX;
        cache->access = segment_index == XXEMUL_X86_CS ? 0x9bu : 0x93u;
        cache->flags = 0u;
        cache->valid = 1u;
    } else if ((selector & ~3u) == 0u && segment_index != XXEMUL_X86_CS && segment_index != XXEMUL_X86_SS) {
        memset(cache, 0, sizeof(*cache));
        cache->valid = 1u;
    } else {
        /* Every failure records the fault a 386 raises, for a DPMI client's exception handler:
         * #GP(selector) for a bad selector or type, then #NP(selector), or #SS(selector) for SS,
         * for a descriptor that is not present (segments loaded on demand, as Borland's RTM does). */
        uint32_t error = (uint32_t)(selector & ~3u);
        emulator->dos_pending_segment_fault = UINT32_C(0x80000000) | (13u << 16u) | ((selector & ~3u) == 0u ? 0u : error);
        status = xxemul_x86_dos_read_descriptor(emulator, selector, ldt_selector, ldt_base, ldt_limit, descriptor, &address);
        if (status != XXEMUL_STATUS_OK) return status;
        cache->access = descriptor[5];
        cache->flags = descriptor[6] >> 4u;
        if ((cache->access & 0x10u) == 0u || (segment_index == XXEMUL_X86_CS && (cache->access & 8u) == 0u) ||
            (segment_index == XXEMUL_X86_SS && (cache->access & 0x0au) != 2u) ||
            (segment_index != XXEMUL_X86_CS && segment_index != XXEMUL_X86_SS && (cache->access & 8u) != 0u && (cache->access & 2u) == 0u)) {
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if ((cache->access & 0x80u) == 0u) {
            emulator->dos_pending_segment_fault = UINT32_C(0x80000000) | ((segment_index == XXEMUL_X86_SS ? 12u : 11u) << 16u) | error;
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        emulator->dos_pending_segment_fault = 0u;
        cache->limit = xxemul_x86_dos_descriptor_limit(descriptor);
        cache->base = xxemul_x86_dos_descriptor_base(descriptor);
        cache->valid = 1u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_load_dos_segment(xxemul *emulator, uint8_t segment_index, uint16_t selector)
{
    xxemul_x86_segment_cache cache;
    xxemul_status status =
        xxemul_x86_decode_dos_segment(emulator, segment_index, selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit, &cache);

    if (status != XXEMUL_STATUS_OK) return status;
    emulator->x86.segment[segment_index] = selector;
    emulator->dos_segments[segment_index] = cache;
    /* Protected mode too: DOS/4GW switches stacks with MOV SS / MOV ESP and interrupts on. */
    if (segment_index == XXEMUL_X86_SS && emulator->in_step) emulator->dos_irq_shadow = 1u;
    if (segment_index == XXEMUL_X86_CS) {
        emulator->mode = (cache.flags & 4u) != 0u ? XXEMUL_MODE_X86_32 : XXEMUL_MODE_X86_16;
    }
    return XXEMUL_STATUS_OK;
}

/* Internal protected-mode substrate shared by segmented guest personalities. */
xxemul_status xxemul_x86_load_segment(xxemul *emulator, uint8_t segment_index, uint16_t selector)
{
    if (!emulator || emulator->arch != XXEMUL_ARCH_X86 || segment_index >= XXEMUL_X86_SEGMENT_COUNT ||
        !(emulator->dos_mode || emulator->x86_segmented)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return xxemul_x86_load_dos_segment(emulator, segment_index, selector);
}

static xxemul_status xxemul_x86_dos_preflight_write_access(xxemul *emulator, uint32_t address, size_t size, int system_access)
{
    size_t done = 0u;

    while (done < size) {
        uint32_t linear = address + (uint32_t)done;
        uint32_t physical;
        uint8_t probe;
        size_t chunk = 0x1000u - (linear & 0xfffu);
        xxemul_status status;

        if (chunk > size - done) chunk = size - done;
        status = xxemul_x86_dos_translate(emulator, linear, 1 | system_access, &physical, NULL);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_read_memory(emulator, (uint64_t)physical + chunk - 1u, &probe, 1u);
        if (status != XXEMUL_STATUS_OK) return status;
        done += chunk;
    }
    return XXEMUL_STATUS_OK;
}

#if XXEMUL_ENABLE_MSDOS
static xxemul_status xxemul_x86_dos_preflight_write(xxemul *emulator, uint32_t address, size_t size)
{
    return xxemul_x86_dos_preflight_write_access(emulator, address, size, 0);
}
#endif

static int xxemul_x86_dos_task_segment_valid(uint8_t segment_index, uint16_t selector, const xxemul_x86_segment_cache *cache, uint8_t cpl)
{
    uint8_t dpl;
    uint8_t rpl = selector & 3u;
    uint8_t code;
    uint8_t conforming;

    if (cache->access == 0u) return segment_index != XXEMUL_X86_CS && segment_index != XXEMUL_X86_SS;
    dpl = (cache->access >> 5u) & 3u;
    code = cache->access & 8u;
    conforming = cache->access & 4u;
    if (segment_index == XXEMUL_X86_CS) return rpl == cpl && (conforming != 0u ? dpl <= cpl : dpl == cpl);
    if (segment_index == XXEMUL_X86_SS) return code == 0u && (cache->access & 2u) != 0u && dpl == cpl && rpl == cpl;
    return (code != 0u && conforming != 0u) || (dpl >= cpl && dpl >= rpl);
}

static xxemul_status xxemul_x86_dos_task_jump(xxemul *emulator, uint16_t target_selector, uint32_t resume_ip, uint64_t *target_ip)
{
    uint8_t old_descriptor[8];
    uint8_t new_descriptor[8];
    uint8_t ldt_descriptor[8];
    uint8_t old_tss[0x68];
    uint8_t saved_tss[0x68];
    uint8_t new_tss[0x68];
    xxemul_x86_segment_cache new_cache[XXEMUL_X86_SEGMENT_COUNT];
    uint16_t new_selector[XXEMUL_X86_SEGMENT_COUNT];
    uint16_t ldt_selector;
    uint32_t old_descriptor_address;
    uint32_t new_descriptor_address;
    uint32_t ldt_descriptor_address;
    uint32_t new_tss_base;
    uint32_t new_tss_limit;
    uint32_t new_ldt_base = 0u;
    uint32_t new_ldt_limit = 0u;
    uint32_t new_cr3;
    uint32_t old_cr3 = emulator->dos_cr3;
    uint32_t entry_ip;
    uint8_t cpl;
    uint8_t byte;
    uint8_t old_access;
    uint8_t new_access;
    uint8_t index;
    xxemul_status status;

    if ((emulator->dos_cr0 & 1u) == 0u || (target_selector & 4u) != 0u || (target_selector & ~7u) == 0u || (emulator->dos_tr_selector & 4u) != 0u ||
        (emulator->dos_tr_selector & ~7u) == 0u || emulator->dos_tr_limit < 0x67u)
        return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_x86_dos_read_descriptor(emulator, emulator->dos_tr_selector, 0u, 0u, 0u, old_descriptor, &old_descriptor_address);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_dos_read_descriptor(emulator, target_selector, 0u, 0u, 0u, new_descriptor, &new_descriptor_address);
    if (status != XXEMUL_STATUS_OK) return status;
    old_access = old_descriptor[5];
    new_access = new_descriptor[5];
    if ((old_access & 0x9fu) != 0x8bu || (new_access & 0x9fu) != 0x89u || (emulator->x86.segment[XXEMUL_X86_CS] & 3u) > ((new_access >> 5u) & 3u) ||
        (target_selector & 3u) > ((new_access >> 5u) & 3u))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    new_tss_base = xxemul_x86_dos_descriptor_base(new_descriptor);
    new_tss_limit = xxemul_x86_dos_descriptor_limit(new_descriptor);
    if (new_tss_limit < 0x67u) return XXEMUL_STATUS_ADDRESS_FAULT;

    status = xxemul_x86_guest_memory(emulator, emulator->dos_tr_base, old_tss, sizeof(old_tss), XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_guest_memory(emulator, new_tss_base, new_tss, sizeof(new_tss), XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;
    memcpy(saved_tss, old_tss, sizeof(saved_tss));
    new_cr3 = xxemul_x86_dos_u32(new_tss + 0x1cu);
    entry_ip = xxemul_x86_dos_u32(new_tss + 0x20u);
    if ((xxemul_x86_dos_u32(new_tss + 0x24u) & 0x20000u) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    ldt_selector = xxemul_x86_dos_u16(new_tss + 0x60u);

    /* Validate incoming descriptors under the new task's page tables. */
    if ((emulator->dos_cr0 & UINT32_C(0x80000000)) != 0u) emulator->dos_cr3 = new_cr3;
    if (ldt_selector != 0u) {
        if ((ldt_selector & 4u) != 0u) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto restore_cr3;
        }
        status = xxemul_x86_dos_read_descriptor(emulator, ldt_selector, 0u, 0u, 0u, ldt_descriptor, &ldt_descriptor_address);
        if (status != XXEMUL_STATUS_OK) goto restore_cr3;
        if ((ldt_descriptor[5] & 0x9fu) != 0x82u) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto restore_cr3;
        }
        new_ldt_base = xxemul_x86_dos_descriptor_base(ldt_descriptor);
        new_ldt_limit = xxemul_x86_dos_descriptor_limit(ldt_descriptor);
    }
    new_selector[XXEMUL_X86_ES] = xxemul_x86_dos_u16(new_tss + 0x48u);
    new_selector[XXEMUL_X86_CS] = xxemul_x86_dos_u16(new_tss + 0x4cu);
    new_selector[XXEMUL_X86_SS] = xxemul_x86_dos_u16(new_tss + 0x50u);
    new_selector[XXEMUL_X86_DS] = xxemul_x86_dos_u16(new_tss + 0x54u);
    new_selector[XXEMUL_X86_FS] = xxemul_x86_dos_u16(new_tss + 0x58u);
    new_selector[XXEMUL_X86_GS] = xxemul_x86_dos_u16(new_tss + 0x5cu);
    cpl = new_selector[XXEMUL_X86_CS] & 3u;
    for (index = 0u; index < XXEMUL_X86_SEGMENT_COUNT; ++index) {
        status = xxemul_x86_decode_dos_segment(emulator, index, new_selector[index], ldt_selector, new_ldt_base, new_ldt_limit, &new_cache[index]);
        if (status != XXEMUL_STATUS_OK) goto restore_cr3;
        if (!xxemul_x86_dos_task_segment_valid(index, new_selector[index], &new_cache[index], cpl)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto restore_cr3;
        }
    }
    if (entry_ip > new_cache[XXEMUL_X86_CS].limit) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto restore_cr3;
    }
    /* Fetch after committing the new task so its paging faults use its TSS. */
    status = XXEMUL_STATUS_OK;
restore_cr3:
    emulator->dos_cr3 = old_cr3;
    if (status != XXEMUL_STATUS_OK) return status;

    status = xxemul_x86_dos_preflight_write_access(emulator, emulator->dos_tr_base, sizeof(old_tss), XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_dos_preflight_write_access(emulator, old_descriptor_address + 5u, 1u, XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_dos_preflight_write_access(emulator, new_descriptor_address + 5u, 1u, XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;

    xxemul_x86_dos_put_u32(saved_tss + 0x20u, resume_ip);
    xxemul_x86_dos_put_u32(saved_tss + 0x24u, (uint32_t)emulator->x86.flags);
    for (index = 0u; index < 8u; ++index) xxemul_x86_dos_put_u32(saved_tss + 0x28u + 4u * index, (uint32_t)emulator->x86.gpr[index]);
    for (index = 0u; index < XXEMUL_X86_SEGMENT_COUNT; ++index) xxemul_x86_dos_put_u16(saved_tss + 0x48u + 4u * index, emulator->x86.segment[index]);
    status = xxemul_x86_guest_memory(emulator, emulator->dos_tr_base, saved_tss, sizeof(saved_tss), 1 | XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;
    byte = (uint8_t)(old_access & 0xfdu);
    status = xxemul_x86_guest_memory(emulator, old_descriptor_address + 5u, &byte, 1u, 1 | XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) {
        xxemul_x86_guest_memory(emulator, emulator->dos_tr_base, old_tss, sizeof(old_tss), 1 | XXEMUL_X86_ACCESS_SYSTEM);
        return status;
    }
    byte = new_access | 2u;
    status = xxemul_x86_guest_memory(emulator, new_descriptor_address + 5u, &byte, 1u, 1 | XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) {
        xxemul_x86_guest_memory(emulator, old_descriptor_address + 5u, &old_access, 1u, 1 | XXEMUL_X86_ACCESS_SYSTEM);
        xxemul_x86_guest_memory(emulator, emulator->dos_tr_base, old_tss, sizeof(old_tss), 1 | XXEMUL_X86_ACCESS_SYSTEM);
        return status;
    }

    if ((emulator->dos_cr0 & UINT32_C(0x80000000)) != 0u) emulator->dos_cr3 = new_cr3;
    emulator->dos_cr0 |= 8u;
    emulator->dos_tr_selector = target_selector;
    emulator->dos_tr_base = new_tss_base;
    emulator->dos_tr_limit = new_tss_limit;
    emulator->dos_ldtr_selector = ldt_selector;
    emulator->dos_ldtr_base = new_ldt_base;
    emulator->dos_ldtr_limit = new_ldt_limit;
    emulator->x86.flags = xxemul_x86_dos_u32(new_tss + 0x24u) | 2u;
    for (index = 0u; index < 8u; ++index) emulator->x86.gpr[index] = xxemul_x86_dos_u32(new_tss + 0x28u + 4u * index);
    for (index = 0u; index < XXEMUL_X86_SEGMENT_COUNT; ++index) {
        emulator->x86.segment[index] = new_selector[index];
        emulator->dos_segments[index] = new_cache[index];
    }
    emulator->mode = (new_cache[XXEMUL_X86_CS].flags & 4u) != 0u ? XXEMUL_MODE_X86_32 : XXEMUL_MODE_X86_16;
    *target_ip = entry_ip;
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_dos_stack_address(const xxemul_x86_segment_cache *cache, uint32_t offset, size_t size, uint32_t *linear)
{
    if (!cache->valid || !xxemul_x86_dos_segment_contains(cache, offset, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *linear = cache->base + offset;
    return XXEMUL_STATUS_OK;
}

#if XXEMUL_ENABLE_MSDOS
static uint8_t xxemul_x86_dos_rom_vector(uint64_t offset)
{
    switch (offset) {
        case XXEMUL_DOS_INT21_THUNK_OFFSET: return 0x21u;
        case XXEMUL_DOS_INT10_THUNK_OFFSET: return 0x10u;
        case XXEMUL_DOS_INT11_THUNK_OFFSET: return 0x11u;
        case XXEMUL_DOS_INT15_THUNK_OFFSET: return 0x15u;
        case XXEMUL_DOS_INT16_THUNK_OFFSET: return 0x16u;
        case XXEMUL_DOS_INT2F_THUNK_OFFSET: return 0x2fu;
        case XXEMUL_DOS_INT33_THUNK_OFFSET:
        case XXEMUL_DOS_INT33_THUNK_OFFSET + 1u: return 0x33u;
        case XXEMUL_DOS_INT12_THUNK_OFFSET: return 0x12u;
        case XXEMUL_DOS_INT13_THUNK_OFFSET: return 0x13u;
        case XXEMUL_DOS_INT14_THUNK_OFFSET: return 0x14u;
        case XXEMUL_DOS_INT17_THUNK_OFFSET: return 0x17u;
        case XXEMUL_DOS_INT1A_THUNK_OFFSET: return 0x1au;
        case XXEMUL_DOS_INT67_THUNK_OFFSET: return 0x67u;
        case XXEMUL_DOS_XMS_INT_THUNK_OFFSET: return XXEMUL_DOS_XMS_VECTOR;
        default: return 0u;
    }
}

static xxemul_status xxemul_x86_dos_host_thunk(xxemul *emulator, uint8_t vector)
{
    uint64_t flags_address;
    uint64_t saved_flags;
    uint64_t status_mask = vector == 0x16u || vector == 0x2fu ? 0u : XXEMUL_X86_FLAG_CF;
    uint16_t ax = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    uint16_t dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t flags_offset = (uint16_t)(emulator->x86.gpr[XXEMUL_X86_RSP] + 4u);
    xxemul_status status;

    status = xxemul_x86_dos_address(emulator, XXEMUL_X86_SS, flags_offset, 2u, &flags_address);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_guest_load_integer(emulator, flags_address, 2u, &saved_flags);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_dos_preflight_write(emulator, (uint32_t)flags_address, 2u);
    if (status != XXEMUL_STATUS_OK) return status;

    /* Real mode only: in protected mode this thunk serves a reflected call. */
    emulator->dos_int21_frame = vector == 0x21u && !(emulator->dos_cr0 & 1u) ? UINT32_C(0x10000) | (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSP] : 0u;
    status = vector == 0x21u ? xxemul_msdos_interrupt(emulator, vector) : xxemul_bios_interrupt(emulator, vector);
    emulator->dos_int21_frame = 0u;
    if (status != XXEMUL_STATUS_OK) return status;
    if (emulator->dos_context_transfer) return XXEMUL_STATUS_OK;
    /* Real BIOS handlers for these software interrupts begin with STI, so a
     * hardware IRQ left pending by an IF-clear caller is delivered during the
     * call. Native service is instantaneous, so reopen one IRQ delivery after
     * it (consumed by the IRQ dispatcher). INT 21h/2Fh (DOS) keep the caller's
     * IF semantics and are excluded. */
    switch (vector) {
        case 0x10u: case 0x11u: case 0x12u: case 0x13u:
        case 0x14u: case 0x16u: case 0x17u: case 0x1au:
            emulator->dos_bios_irq_window = 1u;
            break;
        default:
            break;
    }
    /* The following IRET restores status from the saved return frame. */
    if (vector == 0x21u && ((ax >> 8u) == 0x06u || ax == 0x0c06u) && (uint8_t)dx == 0xffu) status_mask |= XXEMUL_X86_FLAG_ZF;
    if (vector == 0x16u && ((ax >> 8u) == 0x01u || (ax >> 8u) == 0x11u)) status_mask = XXEMUL_X86_FLAG_ZF;
    saved_flags = (saved_flags & ~status_mask) | (emulator->x86.flags & status_mask);
    return xxemul_x86_guest_store_integer(emulator, flags_address, 2u, saved_flags);
}

static int xxemul_x86_dpmi_default_vector(xxemul *emulator, uint8_t vector)
{
    uint8_t gate[8];
    uint32_t at = (uint32_t)vector * 8u;
    if (at + 7u > emulator->dos_idtr_limit ||
        xxemul_x86_guest_memory(emulator, (uint64_t)emulator->dos_idtr_base + at, gate, sizeof(gate), XXEMUL_X86_ACCESS_SYSTEM) != XXEMUL_STATUS_OK)
        return 0;
    return xxemul_x86_dos_u16(gate + 2u) == XXEMUL_DPMI_HOST_SELECTOR && xxemul_x86_dos_u16(gate) == XXEMUL_DPMI_HOST_VECTOR_BASE + (uint32_t)vector * 4u &&
           gate[4] == 0u && gate[5] == (XXEMUL_DPMI_GATE_DPL | (emulator->dos_dpmi_client32 ? 0x8eu : 0x86u)) && xxemul_x86_dos_u16(gate + 6u) == 0u;
}

static uint8_t xxemul_x86_dos_pic_isr(const xxemul *emulator);
static void xxemul_x86_dos_pic_eoi(xxemul *emulator, uint8_t value);
static xxemul_status xxemul_x86_dpmi_host_thunk(xxemul *emulator, uint8_t vector, uint8_t width)
{
    uint32_t mask = (emulator->dos_segments[XXEMUL_X86_SS].flags & 4u) ? UINT32_MAX : UINT16_MAX;
    uint32_t offset = ((uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP] + width * 2u) & mask;
    uint32_t address;
    uint64_t flags, result_mask = XXEMUL_X86_FLAG_CF;
    uint16_t ax = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    uint16_t dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    xxemul_status status;
    if (width != (emulator->dos_dpmi_client32 ? 4u : 2u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_x86_dos_stack_address(emulator->dos_segments + XXEMUL_X86_SS, offset, width, &address);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_guest_load_integer(emulator, address, width, &flags);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_dos_preflight_write(emulator, address, width);
    if (status != XXEMUL_STATUS_OK) return status;
    /* The frame holds the flags of the code that was interrupted: the caller of an INT that a client handler
     * passed on to this old vector, or whatever a hardware interrupt stopped. The status flags of the
     * client's handler chain, which ran in between, mean nothing to the service. Hand it the caller's, as an
     * INT straight through this gate does. A real-mode handler that ends in IRET (every hardware interrupt
     * handler) then gives the same flags back, so the copy below cannot change CF under the interrupted code.
     * The second pass, after the real-mode handler returned, keeps the result. */
    if (emulator->dos_dpmi_resume_host != vector) {
        const uint64_t caller_mask = XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_ZF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_OF;
        emulator->x86.flags = (emulator->x86.flags & ~caller_mask) | (flags & caller_mask);
    }
    if (emulator->dos_dpmi_resume_host != vector && vector >= emulator->dos_pic_master_offset && vector - emulator->dos_pic_master_offset < 8u &&
        (xxemul_x86_dos_pic_isr(emulator) & (1u << (vector - emulator->dos_pic_master_offset))) && !emulator->region_data[vector * 4u] &&
        !emulator->region_data[vector * 4u + 1u] && !emulator->region_data[vector * 4u + 2u] && !emulator->region_data[vector * 4u + 3u]) {
        /* A hardware interrupt that the client passed down, on a line with no real-mode handler (a sound
         * card on another IRQ than the program was set up for). The BIOS handler for unexpected interrupts
         * ends the interrupt at the PIC and returns: the same here, as real mode drops such a request. */
        xxemul_x86_dos_pic_eoi(emulator, (uint8_t)(0x60u | (vector - emulator->dos_pic_master_offset)));
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dpmi_reflect_interrupt(emulator, vector);
    if (status != XXEMUL_STATUS_OK) return status;
    if (emulator->dos_context_transfer) return XXEMUL_STATUS_OK;
    if (vector == 0x21u && ((ax >> 8u) == 0x06u || ax == 0x0c06u) && (uint8_t)dx == 0xffu) result_mask |= XXEMUL_X86_FLAG_ZF;
    flags = (flags & ~result_mask) | (emulator->x86.flags & result_mask);
    return xxemul_x86_guest_store_integer(emulator, address, width, flags);
}
#endif

/* Delivery kinds for xxemul_x86_dos_interrupt_gate. A CPU exception or an
 * external interrupt skips the gate DPL check; only #DF, #TS, #NP, #SS, #GP,
 * #PF, #AC and #CP also push an error code. */
#define XXEMUL_X86_GATE_SOFTWARE 0
#define XXEMUL_X86_GATE_EXCEPTION 1
#define XXEMUL_X86_GATE_ERROR_CODE 2

static xxemul_status xxemul_x86_dos_interrupt_gate(xxemul *emulator, uint8_t vector, uint32_t resume_ip, int kind, uint32_t error_code, uint64_t *target_ip)
{
    int hardware_fault = (kind & XXEMUL_X86_GATE_EXCEPTION) != 0;
    int has_error_code = (kind & XXEMUL_X86_GATE_ERROR_CODE) != 0;
    int frame_access;
    uint8_t gate[8];
    uint8_t stack_pointer[6];
    uint8_t frame[24];
    uint8_t *return_frame;
    uint8_t width;
    uint8_t fetch_byte;
    uint16_t code_selector;
    uint16_t stack_selector = emulator->x86.segment[XXEMUL_X86_SS];
    xxemul_x86_segment_cache code_cache;
    xxemul_x86_segment_cache stack_cache = emulator->dos_segments[XXEMUL_X86_SS];
    uint32_t code_offset;
    uint32_t stack_offset = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP];
    uint32_t frame_offset;
    uint32_t frame_address;
    uint32_t stack_mask;
    uint32_t tss_offset;
    size_t frame_size;
    uint8_t old_cpl = emulator->x86.segment[XXEMUL_X86_CS] & 3u;
    uint8_t new_cpl;
    uint8_t dpl;
    int stack_switch;
    xxemul_status status;

    if ((uint32_t)vector * 8u + 7u > emulator->dos_idtr_limit) return XXEMUL_STATUS_ADDRESS_FAULT;
    if ((emulator->x86.flags & XXEMUL_X86_FLAG_VM) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_x86_guest_memory(emulator, (uint64_t)emulator->dos_idtr_base + (uint32_t)vector * 8u, gate, sizeof(gate), XXEMUL_X86_ACCESS_SYSTEM);
    if (status != XXEMUL_STATUS_OK) return status;
    /* Interrupt gates (type 6/14) and trap gates (type 7/15); a trap gate leaves IF set. */
    if ((gate[5] & 0x96u) != 0x86u || (gate[4] & 0xe0u) != 0u || (!hardware_fault && old_cpl > ((gate[5] >> 5u) & 3u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    width = (gate[5] & 8u) ? 4u : 2u;
    if (width == 2u && xxemul_x86_dos_u16(gate + 6u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return_frame = frame + (has_error_code ? width : 0u);
    code_selector = xxemul_x86_dos_u16(gate + 2u);
    code_offset = xxemul_x86_dos_u16(gate) | ((uint32_t)xxemul_x86_dos_u16(gate + 6u) << 16u);
    status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_CS, code_selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                           &code_cache);
    if (status != XXEMUL_STATUS_OK) return status;
    dpl = (code_cache.access >> 5u) & 3u;
    if (dpl > old_cpl || code_offset > code_cache.limit) return XXEMUL_STATUS_ADDRESS_FAULT;
    new_cpl = (code_cache.access & 4u) != 0u ? old_cpl : dpl;
    /* The handler fetch and its frame are accessed at the handler's CPL. */
    frame_access = new_cpl == 3u ? 0 : XXEMUL_X86_ACCESS_SYSTEM;
    status = xxemul_x86_guest_memory(emulator, code_cache.base + code_offset, &fetch_byte, 1u, frame_access);
    if (status != XXEMUL_STATUS_OK) return status;

    stack_switch = new_cpl < old_cpl;
    if (stack_switch) {
        if (emulator->dos_tr_selector == 0u || emulator->dos_tr_limit < 9u + 8u * new_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;
        tss_offset = 4u + 8u * new_cpl;
        status = xxemul_x86_guest_memory(emulator, emulator->dos_tr_base + tss_offset, stack_pointer, sizeof(stack_pointer), XXEMUL_X86_ACCESS_SYSTEM);
        if (status != XXEMUL_STATUS_OK) return status;
        stack_offset = xxemul_x86_dos_u32(stack_pointer);
        stack_selector = xxemul_x86_dos_u16(stack_pointer + 4u);
        status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_SS, stack_selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                               &stack_cache);
        if (status != XXEMUL_STATUS_OK) return status;
        if ((stack_selector & 3u) != new_cpl || ((stack_cache.access >> 5u) & 3u) != new_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    stack_mask = (stack_cache.flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    frame_size = width * (stack_switch ? 5u : 3u) + (has_error_code ? width : 0u);
    frame_offset = (stack_offset - (uint32_t)frame_size) & stack_mask;
    status = xxemul_x86_dos_stack_address(&stack_cache, frame_offset, frame_size, &frame_address);
    if (status != XXEMUL_STATUS_OK) return status;
    if (width == 4u) {
        if (has_error_code) xxemul_x86_dos_put_u32(frame, error_code);
        xxemul_x86_dos_put_u32(return_frame, resume_ip);
        xxemul_x86_dos_put_u32(return_frame + 4u, emulator->x86.segment[XXEMUL_X86_CS]);
        xxemul_x86_dos_put_u32(return_frame + 8u, (uint32_t)emulator->x86.flags);
        if (stack_switch) {
            xxemul_x86_dos_put_u32(return_frame + 12u, (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP]);
            xxemul_x86_dos_put_u32(return_frame + 16u, emulator->x86.segment[XXEMUL_X86_SS]);
        }
    } else {
        if (has_error_code) xxemul_x86_dos_put_u16(frame, (uint16_t)error_code);
        xxemul_x86_dos_put_u16(return_frame, (uint16_t)resume_ip);
        xxemul_x86_dos_put_u16(return_frame + 2u, emulator->x86.segment[XXEMUL_X86_CS]);
        xxemul_x86_dos_put_u16(return_frame + 4u, (uint16_t)emulator->x86.flags);
        if (stack_switch) {
            xxemul_x86_dos_put_u16(return_frame + 6u, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSP]);
            xxemul_x86_dos_put_u16(return_frame + 8u, emulator->x86.segment[XXEMUL_X86_SS]);
        }
    }
    status = xxemul_x86_dos_preflight_write_access(emulator, frame_address, frame_size, frame_access);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_guest_memory(emulator, frame_address, frame, frame_size, 1 | frame_access);
    if (status != XXEMUL_STATUS_OK) return status;

    if (stack_switch) {
        emulator->x86.segment[XXEMUL_X86_SS] = stack_selector;
        emulator->dos_segments[XXEMUL_X86_SS] = stack_cache;
    }
    emulator->x86.gpr[XXEMUL_X86_RSP] = frame_offset;
    emulator->x86.segment[XXEMUL_X86_CS] = (uint16_t)((code_selector & ~3u) | new_cpl);
    emulator->dos_segments[XXEMUL_X86_CS] = code_cache;
    emulator->mode = (code_cache.flags & 4u) != 0u ? XXEMUL_MODE_X86_32 : XXEMUL_MODE_X86_16;
    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_TF | XXEMUL_X86_FLAG_NT | XXEMUL_X86_FLAG_RF);
    /* DPMI 0.9 preserves the client's virtual IF on software INT 08h-FFh. */
    if ((gate[5] & 1u) == 0u && (!emulator->dos_dpmi_next_selector || hardware_fault || vector < 8u))
        emulator->x86.flags &= ~XXEMUL_X86_FLAG_IF;
    *target_ip = code_offset;
    return XXEMUL_STATUS_OK;
}

/* Far CALL or JMP through a 286 (type 4) or 386 (type 12) call gate. A CALL to a more
 * privileged non-conforming segment switches to the TSS stack of the target level, pushes
 * the caller's SS:ESP, copies the gate's parameter words and pushes CS:EIP; RETF with an
 * outer privilege level undoes it. */
static xxemul_status xxemul_x86_dos_call_gate(xxemul *emulator, const uint8_t *gate, uint16_t gate_selector, int is_call, uint32_t resume_ip, uint64_t *target_ip)
{
    uint8_t width = (gate[5] & 8u) ? 4u : 2u;
    uint8_t params = gate[4] & 0x1fu;
    uint16_t code_selector = xxemul_x86_dos_u16(gate + 2u);
    uint32_t code_offset = xxemul_x86_dos_u16(gate) | (width == 4u ? (uint32_t)xxemul_x86_dos_u16(gate + 6u) << 16u : 0u);
    uint8_t old_cpl = emulator->x86.segment[XXEMUL_X86_CS] & 3u;
    uint8_t gate_dpl = (gate[5] >> 5u) & 3u;
    uint8_t dpl, new_cpl;
    xxemul_x86_segment_cache code_cache;
    xxemul_x86_segment_cache stack_cache = emulator->dos_segments[XXEMUL_X86_SS];
    uint16_t stack_selector = emulator->x86.segment[XXEMUL_X86_SS];
    uint32_t stack_offset = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP];
    uint32_t old_stack_mask = (stack_cache.flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    uint32_t stack_mask, frame_offset, frame_address;
    uint8_t frame[8 + 4 * 31 + 8];
    size_t frame_size;
    size_t i;
    int stack_switch;
    xxemul_status status;

    if ((gate[5] & 0x80u) == 0u || gate_dpl < old_cpl || gate_dpl < (gate_selector & 3u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_CS, code_selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                           &code_cache);
    if (status != XXEMUL_STATUS_OK) return status;
    dpl = (code_cache.access >> 5u) & 3u;
    if (dpl > old_cpl || code_offset > code_cache.limit) return XXEMUL_STATUS_ADDRESS_FAULT;
    new_cpl = (code_cache.access & 4u) != 0u ? old_cpl : dpl;
    if (!is_call && new_cpl != old_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;
    stack_switch = is_call && new_cpl < old_cpl;
    if (stack_switch) {
        uint8_t stack_pointer[6];
        uint8_t tss_descriptor[8];
        uint32_t tss_descriptor_address;
        int tss32 = xxemul_x86_dos_read_descriptor(emulator, emulator->dos_tr_selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                                   tss_descriptor, &tss_descriptor_address) != XXEMUL_STATUS_OK || (tss_descriptor[5] & 8u) != 0u;
        uint32_t tss_offset = tss32 ? 4u + 8u * new_cpl : 2u + 4u * new_cpl;
        if (emulator->dos_tr_selector == 0u || emulator->dos_tr_limit < tss_offset + (tss32 ? 5u : 3u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        status = xxemul_x86_guest_memory(emulator, emulator->dos_tr_base + tss_offset, stack_pointer, tss32 ? 6u : 4u, XXEMUL_X86_ACCESS_SYSTEM);
        if (status != XXEMUL_STATUS_OK) return status;
        stack_offset = tss32 ? xxemul_x86_dos_u32(stack_pointer) : xxemul_x86_dos_u16(stack_pointer);
        stack_selector = tss32 ? xxemul_x86_dos_u16(stack_pointer + 4u) : xxemul_x86_dos_u16(stack_pointer + 2u);
        status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_SS, stack_selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                               &stack_cache);
        if (status != XXEMUL_STATUS_OK) return status;
        if ((stack_selector & 3u) != new_cpl || ((stack_cache.access >> 5u) & 3u) != new_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    stack_mask = (stack_cache.flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    if (is_call) {
        /* frame, lowest address first: EIP, CS, parameters, ESP, SS */
        frame_size = (size_t)width * (2u + (stack_switch ? 2u + params : 0u));
        if (width == 4u) {
            xxemul_x86_dos_put_u32(frame, resume_ip);
            xxemul_x86_dos_put_u32(frame + 4u, emulator->x86.segment[XXEMUL_X86_CS]);
        } else {
            xxemul_x86_dos_put_u16(frame, (uint16_t)resume_ip);
            xxemul_x86_dos_put_u16(frame + 2u, emulator->x86.segment[XXEMUL_X86_CS]);
        }
        if (stack_switch) {
            uint32_t old_address;
            if (params != 0u) {
                status = xxemul_x86_dos_stack_address(&emulator->dos_segments[XXEMUL_X86_SS], (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP] & old_stack_mask,
                                                      (size_t)width * params, &old_address);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_guest_memory(emulator, old_address, frame + (size_t)width * 2u, (size_t)width * params, 0);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            i = (size_t)width * (2u + params);
            if (width == 4u) {
                xxemul_x86_dos_put_u32(frame + i, (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP]);
                xxemul_x86_dos_put_u32(frame + i + 4u, emulator->x86.segment[XXEMUL_X86_SS]);
            } else {
                xxemul_x86_dos_put_u16(frame + i, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSP]);
                xxemul_x86_dos_put_u16(frame + i + 2u, emulator->x86.segment[XXEMUL_X86_SS]);
            }
        }
        frame_offset = (stack_offset - (uint32_t)frame_size) & stack_mask;
        status = xxemul_x86_dos_stack_address(&stack_cache, frame_offset, frame_size, &frame_address);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_x86_dos_preflight_write_access(emulator, frame_address, frame_size, new_cpl == 3u ? 0 : XXEMUL_X86_ACCESS_SYSTEM);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_x86_guest_memory(emulator, frame_address, frame, frame_size, 1 | (new_cpl == 3u ? 0 : XXEMUL_X86_ACCESS_SYSTEM));
        if (status != XXEMUL_STATUS_OK) return status;
        if (stack_switch) {
            emulator->x86.segment[XXEMUL_X86_SS] = stack_selector;
            emulator->dos_segments[XXEMUL_X86_SS] = stack_cache;
        }
        emulator->x86.gpr[XXEMUL_X86_RSP] = stack_mask == UINT16_MAX ? (emulator->x86.gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | frame_offset : frame_offset;
        if (stack_switch) emulator->x86.gpr[XXEMUL_X86_RSP] = frame_offset;
    }
    emulator->x86.segment[XXEMUL_X86_CS] = (uint16_t)((code_selector & ~3u) | new_cpl);
    emulator->dos_segments[XXEMUL_X86_CS] = code_cache;
    emulator->mode = (code_cache.flags & 4u) != 0u ? XXEMUL_MODE_X86_32 : XXEMUL_MODE_X86_16;
    *target_ip = code_offset;
    return XXEMUL_STATUS_OK;
}

#if XXEMUL_ENABLE_MSDOS
static xxemul_status xxemul_x86_dos_protected_iret(xxemul *emulator, uint8_t width, uint64_t *target_ip)
{
    uint8_t frame[20];
    uint8_t fetch_byte;
    uint32_t stack_mask = (emulator->dos_segments[XXEMUL_X86_SS].flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    uint32_t stack_offset = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP] & stack_mask;
    uint32_t stack_address;
    uint32_t return_offset;
    uint32_t return_stack_offset = 0u;
    uint32_t return_flags;
    uint16_t return_cs;
    uint16_t return_ss = 0u;
    uint8_t old_cpl = emulator->x86.segment[XXEMUL_X86_CS] & 3u;
    uint8_t new_cpl;
    uint8_t dpl;
    size_t frame_size = (size_t)width * 3u;
    xxemul_x86_segment_cache code_cache;
    xxemul_x86_segment_cache stack_cache = {0};
    xxemul_status status;

    if ((emulator->x86.flags & (XXEMUL_X86_FLAG_NT | XXEMUL_X86_FLAG_VM)) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_x86_dos_stack_address(&emulator->dos_segments[XXEMUL_X86_SS], stack_offset, frame_size, &stack_address);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_guest_memory(emulator, stack_address, frame, frame_size, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    return_offset = width == 4u ? xxemul_x86_dos_u32(frame) : xxemul_x86_dos_u16(frame);
    return_cs = width == 4u ? (uint16_t)xxemul_x86_dos_u32(frame + width) : xxemul_x86_dos_u16(frame + width);
    return_flags = width == 4u ? xxemul_x86_dos_u32(frame + width * 2u) : xxemul_x86_dos_u16(frame + width * 2u);
    new_cpl = return_cs & 3u;
    if (new_cpl < old_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (new_cpl > old_cpl) {
        frame_size = (size_t)width * 5u;
        status = xxemul_x86_dos_stack_address(&emulator->dos_segments[XXEMUL_X86_SS], stack_offset, frame_size, &stack_address);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_x86_guest_memory(emulator, stack_address, frame, frame_size, 0);
        if (status != XXEMUL_STATUS_OK) return status;
        return_stack_offset = width == 4u ? xxemul_x86_dos_u32(frame + width * 3u) : xxemul_x86_dos_u16(frame + width * 3u);
        return_ss = width == 4u ? (uint16_t)xxemul_x86_dos_u32(frame + width * 4u) : xxemul_x86_dos_u16(frame + width * 4u);
        status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_SS, return_ss, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                               &stack_cache);
        if (status != XXEMUL_STATUS_OK) return status;
        if ((return_ss & 3u) != new_cpl || ((stack_cache.access >> 5u) & 3u) != new_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    status =
        xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_CS, return_cs, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit, &code_cache);
    if (status != XXEMUL_STATUS_OK) return status;
    dpl = (code_cache.access >> 5u) & 3u;
    if (((code_cache.access & 4u) != 0u ? dpl > new_cpl : dpl != new_cpl) || return_offset > code_cache.limit) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_x86_guest_memory(emulator, code_cache.base + return_offset, &fetch_byte, 1u, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    if (width == 2u) return_flags |= (uint32_t)emulator->x86.flags & 0xffff0000u;
    if ((return_flags & XXEMUL_X86_FLAG_VM) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (old_cpl != 0u) return_flags = (return_flags & ~UINT32_C(0x3000)) | ((uint32_t)emulator->x86.flags & 0x3000u);
    /* A DPMI client's interrupt flag is virtual (its CLI/STI are not
     * privileged here), and a host resumes an interrupted client with the
     * interrupt state it had: the IRET that ends its hardware interrupt
     * handler restores IF from the frame. */
    if (old_cpl > ((emulator->x86.flags >> 12u) & 3u) && !(emulator->dos_mode && emulator->dos_dpmi_next_selector != 0u))
        return_flags = (return_flags & ~(uint32_t)XXEMUL_X86_FLAG_IF) | ((uint32_t)emulator->x86.flags & XXEMUL_X86_FLAG_IF);

    if (new_cpl > old_cpl) {
        emulator->x86.segment[XXEMUL_X86_SS] = return_ss;
        emulator->dos_segments[XXEMUL_X86_SS] = stack_cache;
        emulator->x86.gpr[XXEMUL_X86_RSP] = return_stack_offset;
    } else {
        emulator->x86.gpr[XXEMUL_X86_RSP] = (stack_offset + (uint32_t)frame_size) & stack_mask;
    }
    emulator->x86.segment[XXEMUL_X86_CS] = return_cs;
    emulator->dos_segments[XXEMUL_X86_CS] = code_cache;
    emulator->mode = (code_cache.flags & 4u) != 0u ? XXEMUL_MODE_X86_32 : XXEMUL_MODE_X86_16;
    emulator->x86.flags = return_flags | 2u;
    *target_ip = return_offset;
    return XXEMUL_STATUS_OK;
}
#endif

/* {index, size, shift, is_ip, is_segment}; size 0 marks a register without a general view. */
static const xxemul_x86_register_view xxemul_x86_register_views[] = {
    [CDISASM_X86_REG_AL] = {0, 1, 0, 0, 0},
    [CDISASM_X86_REG_CL] = {1, 1, 0, 0, 0},
    [CDISASM_X86_REG_DL] = {2, 1, 0, 0, 0},
    [CDISASM_X86_REG_BL] = {3, 1, 0, 0, 0},
    [CDISASM_X86_REG_AH] = {0, 1, 8, 0, 0},
    [CDISASM_X86_REG_CH] = {1, 1, 8, 0, 0},
    [CDISASM_X86_REG_DH] = {2, 1, 8, 0, 0},
    [CDISASM_X86_REG_BH] = {3, 1, 8, 0, 0},
    [CDISASM_X86_REG_SPL] = {4, 1, 0, 0, 0},
    [CDISASM_X86_REG_BPL] = {5, 1, 0, 0, 0},
    [CDISASM_X86_REG_SIL] = {6, 1, 0, 0, 0},
    [CDISASM_X86_REG_DIL] = {7, 1, 0, 0, 0},
    [CDISASM_X86_REG_R8B] = {8, 1, 0, 0, 0},
    [CDISASM_X86_REG_R9B] = {9, 1, 0, 0, 0},
    [CDISASM_X86_REG_R10B] = {10, 1, 0, 0, 0},
    [CDISASM_X86_REG_R11B] = {11, 1, 0, 0, 0},
    [CDISASM_X86_REG_R12B] = {12, 1, 0, 0, 0},
    [CDISASM_X86_REG_R13B] = {13, 1, 0, 0, 0},
    [CDISASM_X86_REG_R14B] = {14, 1, 0, 0, 0},
    [CDISASM_X86_REG_R15B] = {15, 1, 0, 0, 0},
    [CDISASM_X86_REG_AX] = {0, 2, 0, 0, 0},
    [CDISASM_X86_REG_CX] = {1, 2, 0, 0, 0},
    [CDISASM_X86_REG_DX] = {2, 2, 0, 0, 0},
    [CDISASM_X86_REG_BX] = {3, 2, 0, 0, 0},
    [CDISASM_X86_REG_SP] = {4, 2, 0, 0, 0},
    [CDISASM_X86_REG_BP] = {5, 2, 0, 0, 0},
    [CDISASM_X86_REG_SI] = {6, 2, 0, 0, 0},
    [CDISASM_X86_REG_DI] = {7, 2, 0, 0, 0},
    [CDISASM_X86_REG_R8W] = {8, 2, 0, 0, 0},
    [CDISASM_X86_REG_R9W] = {9, 2, 0, 0, 0},
    [CDISASM_X86_REG_R10W] = {10, 2, 0, 0, 0},
    [CDISASM_X86_REG_R11W] = {11, 2, 0, 0, 0},
    [CDISASM_X86_REG_R12W] = {12, 2, 0, 0, 0},
    [CDISASM_X86_REG_R13W] = {13, 2, 0, 0, 0},
    [CDISASM_X86_REG_R14W] = {14, 2, 0, 0, 0},
    [CDISASM_X86_REG_R15W] = {15, 2, 0, 0, 0},
    [CDISASM_X86_REG_EAX] = {0, 4, 0, 0, 0},
    [CDISASM_X86_REG_ECX] = {1, 4, 0, 0, 0},
    [CDISASM_X86_REG_EDX] = {2, 4, 0, 0, 0},
    [CDISASM_X86_REG_EBX] = {3, 4, 0, 0, 0},
    [CDISASM_X86_REG_ESP] = {4, 4, 0, 0, 0},
    [CDISASM_X86_REG_EBP] = {5, 4, 0, 0, 0},
    [CDISASM_X86_REG_ESI] = {6, 4, 0, 0, 0},
    [CDISASM_X86_REG_EDI] = {7, 4, 0, 0, 0},
    [CDISASM_X86_REG_R8D] = {8, 4, 0, 0, 0},
    [CDISASM_X86_REG_R9D] = {9, 4, 0, 0, 0},
    [CDISASM_X86_REG_R10D] = {10, 4, 0, 0, 0},
    [CDISASM_X86_REG_R11D] = {11, 4, 0, 0, 0},
    [CDISASM_X86_REG_R12D] = {12, 4, 0, 0, 0},
    [CDISASM_X86_REG_R13D] = {13, 4, 0, 0, 0},
    [CDISASM_X86_REG_R14D] = {14, 4, 0, 0, 0},
    [CDISASM_X86_REG_R15D] = {15, 4, 0, 0, 0},
    [CDISASM_X86_REG_RAX] = {0, 8, 0, 0, 0},
    [CDISASM_X86_REG_RCX] = {1, 8, 0, 0, 0},
    [CDISASM_X86_REG_RDX] = {2, 8, 0, 0, 0},
    [CDISASM_X86_REG_RBX] = {3, 8, 0, 0, 0},
    [CDISASM_X86_REG_RSP] = {4, 8, 0, 0, 0},
    [CDISASM_X86_REG_RBP] = {5, 8, 0, 0, 0},
    [CDISASM_X86_REG_RSI] = {6, 8, 0, 0, 0},
    [CDISASM_X86_REG_RDI] = {7, 8, 0, 0, 0},
    [CDISASM_X86_REG_R8] = {8, 8, 0, 0, 0},
    [CDISASM_X86_REG_R9] = {9, 8, 0, 0, 0},
    [CDISASM_X86_REG_R10] = {10, 8, 0, 0, 0},
    [CDISASM_X86_REG_R11] = {11, 8, 0, 0, 0},
    [CDISASM_X86_REG_R12] = {12, 8, 0, 0, 0},
    [CDISASM_X86_REG_R13] = {13, 8, 0, 0, 0},
    [CDISASM_X86_REG_R14] = {14, 8, 0, 0, 0},
    [CDISASM_X86_REG_R15] = {15, 8, 0, 0, 0},
    [CDISASM_X86_REG_IP] = {0, 2, 0, 1, 0},
    [CDISASM_X86_REG_EIP] = {0, 4, 0, 1, 0},
    [CDISASM_X86_REG_RIP] = {0, 8, 0, 1, 0},
    [CDISASM_X86_REG_ES] = {0, 2, 0, 0, 1},
    [CDISASM_X86_REG_CS] = {1, 2, 0, 0, 1},
    [CDISASM_X86_REG_SS] = {2, 2, 0, 0, 1},
    [CDISASM_X86_REG_DS] = {3, 2, 0, 0, 1},
    [CDISASM_X86_REG_FS] = {4, 2, 0, 0, 1},
    [CDISASM_X86_REG_GS] = {5, 2, 0, 0, 1},
};

static int xxemul_x86_register_view_get(cdisasm_x86_reg_id register_id, xxemul_x86_register_view *view)
{
    if (view == NULL || register_id >= sizeof(xxemul_x86_register_views) / sizeof(xxemul_x86_register_views[0]) ||
        xxemul_x86_register_views[register_id].size == 0u) return 0;
    *view = xxemul_x86_register_views[register_id];
    return 1;
}

static xxemul_status xxemul_x86_read_register(const xxemul *emulator, cdisasm_x86_reg_id register_id, uint64_t next_ip, uint64_t *value)
{
    xxemul_x86_register_view view;
    uint64_t raw;

    if (value == NULL) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR0) {
        *value = emulator->dos_cr0 | 0x10u;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR2) {
        *value = emulator->dos_cr2;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR3) {
        *value = emulator->dos_cr3;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR4) {
        *value = emulator->dos_cr4;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id >= CDISASM_X86_REG_DR0 && register_id <= CDISASM_X86_REG_DR7) {
        *value = emulator->dos_dr[register_id - CDISASM_X86_REG_DR0];
        return XXEMUL_STATUS_OK;
    }
    if (!xxemul_x86_register_view_get(register_id, &view)) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    raw = view.is_ip ? next_ip : (view.is_segment ? emulator->x86.segment[view.index] : emulator->x86.gpr[view.index]);
    *value = (raw >> view.shift) & xxemul_mask_for_size(view.size);
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_write_register(xxemul *emulator, cdisasm_x86_reg_id register_id, uint64_t value)
{
    xxemul_x86_register_view view;
    uint64_t mask;
    uint64_t raw;
    uint8_t index;

    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR0) {
        if ((value & UINT32_C(0x80000001)) == UINT32_C(0x80000000)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if ((emulator->dos_cr0 & 1u) == 0u && (value & 1u) != 0u) {
            for (index = 0u; index < 6u; ++index) {
                if (!emulator->dos_segments[index].valid) {
                    xxemul_status status = xxemul_x86_load_dos_segment(emulator, index, emulator->x86.segment[index]);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
            }
        }
        emulator->dos_cr0 = (uint32_t)value | 0x10u;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR3) {
        emulator->dos_cr3 = (uint32_t)value;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR4) {
        /* DOS extenders read CR4 and write it back (TSD, PGE, OSFXSR). Paging with 4 MB pages or PAE is not emulated. */
        if ((value & 0x30u) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        emulator->dos_cr4 = (uint32_t)value;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id == CDISASM_X86_REG_CR2) {
        emulator->dos_cr2 = (uint32_t)value;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->dos_mode && register_id >= CDISASM_X86_REG_DR0 && register_id <= CDISASM_X86_REG_DR7) {
        emulator->dos_dr[register_id - CDISASM_X86_REG_DR0] = (uint32_t)value;
        return XXEMUL_STATUS_OK;
    }
    if (!xxemul_x86_register_view_get(register_id, &view) || view.is_ip) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (view.is_segment) {
        if (view.index == XXEMUL_X86_CS) {
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        return (emulator->dos_mode || emulator->x86_segmented) ? xxemul_x86_load_dos_segment(emulator, view.index, (uint16_t)value)
                                  : (emulator->x86.segment[view.index] = (uint16_t)value, XXEMUL_STATUS_OK);
    }
    mask = xxemul_mask_for_size(view.size);
    raw = emulator->x86.gpr[view.index];
    if (view.size == 4u && emulator->mode == XXEMUL_MODE_X86_64) {
        emulator->x86.gpr[view.index] = value & mask;
    } else {
        mask <<= view.shift;
        emulator->x86.gpr[view.index] = (raw & ~mask) | ((value << view.shift) & mask);
    }
    if (emulator->mode != XXEMUL_MODE_X86_64) {
        emulator->x86.gpr[view.index] &= UINT32_MAX;
    }
    return XXEMUL_STATUS_OK;
}

static int xxemul_x86_parity_even(uint8_t value)
{
    /* Bit n of the constant is set when the nibble n has an even number of ones. */
    return (int)((0x9669u >> ((value ^ (value >> 4u)) & 15u)) & 1u);
}

static void xxemul_x86_set_szp_flags(xxemul *emulator, uint64_t result, uint8_t size)
{
    uint64_t mask = xxemul_mask_for_size(size);
    uint64_t sign = UINT64_C(1) << (size * 8u - 1u);

    result &= mask;
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_ZF | XXEMUL_X86_FLAG_PF)) |
                          ((uint64_t)(result == 0u) * XXEMUL_X86_FLAG_ZF) | ((uint64_t)((result & sign) != 0u) * XXEMUL_X86_FLAG_SF) |
                          ((uint64_t)(xxemul_x86_parity_even((uint8_t)result) != 0) * XXEMUL_X86_FLAG_PF);
}

static void xxemul_x86_set_logic_flags(xxemul *emulator, uint64_t result, uint8_t size)
{
    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF);
    xxemul_x86_set_szp_flags(emulator, result, size);
}

static void xxemul_x86_set_add_flags(xxemul *emulator, uint64_t left, uint64_t right, uint64_t result, uint8_t size)
{
    uint64_t mask = xxemul_mask_for_size(size);
    uint64_t sign = UINT64_C(1) << (size * 8u - 1u);
    uint64_t truncated_left = left & mask;
    uint64_t truncated_right = right & mask;
    uint64_t truncated_result = result & mask;

    /* No branches: guest flags are close to random, so the host mispredicts them. AF is bit 4, like the half carry. */
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF)) |
                          ((uint64_t)(truncated_result < truncated_left) * XXEMUL_X86_FLAG_CF) |
                          ((uint64_t)(((~(truncated_left ^ truncated_right) & (truncated_left ^ truncated_result)) & sign) != 0u) * XXEMUL_X86_FLAG_OF) |
                          ((truncated_left ^ truncated_right ^ truncated_result) & XXEMUL_X86_FLAG_AF);
    xxemul_x86_set_szp_flags(emulator, truncated_result, size);
}

static void xxemul_x86_set_sub_flags(xxemul *emulator, uint64_t left, uint64_t right, uint64_t result, uint8_t size)
{
    uint64_t mask = xxemul_mask_for_size(size);
    uint64_t sign = UINT64_C(1) << (size * 8u - 1u);
    uint64_t truncated_left = left & mask;
    uint64_t truncated_right = right & mask;
    uint64_t truncated_result = result & mask;

    /* No branches: guest flags are close to random, so the host mispredicts them. AF is bit 4, like the half carry. */
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF)) |
                          ((uint64_t)(truncated_left < truncated_right) * XXEMUL_X86_FLAG_CF) |
                          ((uint64_t)((((truncated_left ^ truncated_right) & (truncated_left ^ truncated_result)) & sign) != 0u) * XXEMUL_X86_FLAG_OF) |
                          ((truncated_left ^ truncated_right ^ truncated_result) & XXEMUL_X86_FLAG_AF);
    xxemul_x86_set_szp_flags(emulator, truncated_result, size);
}

static xxemul_status xxemul_x86_effective_offset(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                 uint64_t *address)
{
    uint64_t result = UINT64_C(0);
    uint64_t value;
    uint64_t displacement = UINT64_C(0);
    xxemul_status status;

    if (address == NULL || operand->type != CDISASM_OPERAND_MEMORY) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if ((operand->flags & CDISASM_OPERAND_FLAG_HAS_ADDRESS) != 0u) {
        *address = operand->address & xxemul_x86_operand_address_mask(emulator, instruction);
        return XXEMUL_STATUS_OK;
    }
    if (operand->base_reg != CDISASM_X86_REG_NONE) {
        status = xxemul_x86_read_register(emulator, operand->base_reg, next_ip, &value);
        if (status != XXEMUL_STATUS_OK) {
            return status;
        }
        result += value;
    }
    if (operand->index_reg != CDISASM_X86_REG_NONE) {
        status = xxemul_x86_read_register(emulator, operand->index_reg, next_ip, &value);
        if (status != XXEMUL_STATUS_OK) {
            return status;
        }
        result += value * (operand->scale == 0u ? 1u : operand->scale);
    }
    if ((operand->flags & CDISASM_OPERAND_FLAG_HAS_DISPLACEMENT) != 0u) {
        displacement = operand->imm;
    }
    *address = (result + displacement) & xxemul_x86_operand_address_mask(emulator, instruction);
    return XXEMUL_STATUS_OK;
}

/* Non-DOS offsets are already truncated to their instruction address size.
 * FS/GS bases are added afterwards, exactly as for ordinary memory operands. */
static uint64_t xxemul_x86_flat_segment_address(xxemul *emulator, const cdisasm_x86_operand *operand, uint64_t offset)
{
    if (operand->segment_reg == CDISASM_X86_REG_FS || operand->segment_reg == CDISASM_X86_REG_GS) {
        uint8_t segment_index = (uint8_t)(operand->segment_reg - CDISASM_X86_REG_ES);
        uint64_t base = 0;
        (void)xxemul_x86_get_segment_base(emulator, segment_index, &base);
        offset += base;
        /* Thread memory below its base, GS:[-4], wraps at 4 GB: the segments are flat there. Windows limits FS to the TEB. */
        if (emulator->linux_process != NULL && emulator->mode != XXEMUL_MODE_X86_64) offset = (uint32_t)offset;
    }
    return offset;
}

static xxemul_status xxemul_x86_effective_address(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                  uint64_t *address)
{
    uint64_t offset;
    uint8_t segment_index = XXEMUL_X86_DS;
    xxemul_status status = xxemul_x86_effective_offset(emulator, instruction, operand, next_ip, &offset);

    if (status != XXEMUL_STATUS_OK || !(emulator->dos_mode || emulator->x86_segmented)) {
        if (status == XXEMUL_STATUS_OK) {
            *address = xxemul_x86_flat_segment_address(emulator, operand, offset);
        }
        return status;
    }
    if (operand->segment_reg >= CDISASM_X86_REG_ES && operand->segment_reg <= CDISASM_X86_REG_GS) {
        segment_index = (uint8_t)(operand->segment_reg - CDISASM_X86_REG_ES);
    } else if (operand->base_reg == CDISASM_X86_REG_BP || operand->base_reg == CDISASM_X86_REG_SP || operand->base_reg == CDISASM_X86_REG_EBP ||
               operand->base_reg == CDISASM_X86_REG_ESP || operand->base_reg == CDISASM_X86_REG_RBP || operand->base_reg == CDISASM_X86_REG_RSP) {
        segment_index = XXEMUL_X86_SS;
    }
    return xxemul_x86_dos_address(emulator, segment_index, offset, operand->size, address);
}

/* Real mode: an operand that straddles offset FFFFh of a 64K segment continues
 * at offset 0 of the same segment, as on the 8086 (and in DOSBox). Programs
 * whose stack frame sits at the very top of the stack segment rely on it. */
static xxemul_status xxemul_x86_real_wrap_access(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                 uint64_t *value, int writing)
{
    uint64_t offset, address;
    uint8_t segment_index = XXEMUL_X86_DS, byte;
    unsigned i;
    xxemul_status status;

    if (!emulator->dos_mode || (emulator->dos_cr0 & 1u) != 0u || operand->size < 2u) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_x86_effective_offset(emulator, instruction, operand, next_ip, &offset);
    if (status != XXEMUL_STATUS_OK) return status;
    if (offset > 0xffffu || offset + operand->size <= 0x10000u) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (operand->segment_reg >= CDISASM_X86_REG_ES && operand->segment_reg <= CDISASM_X86_REG_GS) segment_index = (uint8_t)(operand->segment_reg - CDISASM_X86_REG_ES);
    else if (operand->base_reg == CDISASM_X86_REG_BP || operand->base_reg == CDISASM_X86_REG_SP || operand->base_reg == CDISASM_X86_REG_EBP || operand->base_reg == CDISASM_X86_REG_ESP)
        segment_index = XXEMUL_X86_SS;
    if (emulator->dos_segments[segment_index].valid && emulator->dos_segments[segment_index].limit != 0xffffu) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!writing) *value = 0u;
    for (i = 0u; i < operand->size; ++i) {
        status = xxemul_x86_dos_address(emulator, segment_index, (offset + i) & 0xffffu, 1u, &address);
        if (status != XXEMUL_STATUS_OK) return status;
        if (writing) {
            byte = (uint8_t)(*value >> (i * 8u));
            status = xxemul_x86_guest_memory(emulator, address, &byte, 1u, 1);
        } else {
            status = xxemul_x86_guest_memory(emulator, address, &byte, 1u, 0);
            *value |= (uint64_t)byte << (i * 8u);
        }
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_read_operand_tracked(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                     uint64_t *value, uint32_t *page_fault_error)
{
    uint64_t address;
    xxemul_status status;

    if (operand == NULL || value == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    switch (operand->type) {
        case CDISASM_OPERAND_REGISTER: return xxemul_x86_read_register(emulator, operand->reg, next_ip, value);
        case CDISASM_OPERAND_IMMEDIATE:
            if ((operand->flags & CDISASM_OPERAND_FLAG_PC_RELATIVE) != 0u) {
                *value = operand->imm;
                return XXEMUL_STATUS_OK;
            }
            *value = (operand->flags & CDISASM_OPERAND_FLAG_SIGNED) != 0u ? xxemul_sign_extend(operand->imm, operand->size) : operand->imm;
            return XXEMUL_STATUS_OK;
        case CDISASM_OPERAND_MEMORY:
            if (operand->size == 0u || operand->size > 8u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            status = xxemul_x86_effective_address(emulator, instruction, operand, next_ip, &address);
            if (status == XXEMUL_STATUS_ADDRESS_FAULT) return xxemul_x86_real_wrap_access(emulator, instruction, operand, next_ip, value, 0);
            return status == XXEMUL_STATUS_OK ? xxemul_x86_guest_load_integer_tracked(emulator, address, operand->size, value, page_fault_error) : status;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}

static xxemul_status xxemul_x86_read_operand(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                             uint64_t *value)
{
    return xxemul_x86_read_operand_tracked(emulator, instruction, operand, next_ip, value, NULL);
}

static xxemul_status xxemul_x86_write_operand_tracked(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                      uint64_t value, uint32_t *page_fault_error)
{
    uint64_t address;
    xxemul_status status;

    if (operand == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (operand->type == CDISASM_OPERAND_REGISTER) {
        return xxemul_x86_write_register(emulator, operand->reg, value);
    }
    if (operand->type != CDISASM_OPERAND_MEMORY || operand->size == 0u || operand->size > 8u) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    status = xxemul_x86_effective_address(emulator, instruction, operand, next_ip, &address);
    if (status == XXEMUL_STATUS_ADDRESS_FAULT) return xxemul_x86_real_wrap_access(emulator, instruction, operand, next_ip, &value, 1);
    return status == XXEMUL_STATUS_OK ? xxemul_x86_guest_store_integer_tracked(emulator, address, operand->size, value, page_fault_error) : status;
}

static xxemul_status xxemul_x86_write_operand(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                              uint64_t value)
{
    return xxemul_x86_write_operand_tracked(emulator, instruction, operand, next_ip, value, NULL);
}

/* Plain integer instructions need none of the per-step privilege, MMX and
 * x87 checks. The answer depends on the instruction alone. */
static int xxemul_x86_plain_instruction(const cdisasm_x86_instruction *instruction)
{
    unsigned index;

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_MOV:
        case CDISASM_X86_NAME_MOVZX:
        case CDISASM_X86_NAME_MOVSX:
        case CDISASM_X86_NAME_LEA:
        case CDISASM_X86_NAME_ADD:
        case CDISASM_X86_NAME_ADC:
        case CDISASM_X86_NAME_SUB:
        case CDISASM_X86_NAME_SBB:
        case CDISASM_X86_NAME_CMP:
        case CDISASM_X86_NAME_TEST:
        case CDISASM_X86_NAME_AND:
        case CDISASM_X86_NAME_OR:
        case CDISASM_X86_NAME_XOR:
        case CDISASM_X86_NAME_NOT:
        case CDISASM_X86_NAME_NEG:
        case CDISASM_X86_NAME_INC:
        case CDISASM_X86_NAME_DEC:
        case CDISASM_X86_NAME_SHL:
        case CDISASM_X86_NAME_SHR:
        case CDISASM_X86_NAME_SAR:
        case CDISASM_X86_NAME_ROL:
        case CDISASM_X86_NAME_ROR:
        case CDISASM_X86_NAME_RCL:
        case CDISASM_X86_NAME_RCR:
        case CDISASM_X86_NAME_IMUL:
        case CDISASM_X86_NAME_MUL:
        case CDISASM_X86_NAME_DIV:
        case CDISASM_X86_NAME_PUSH:
        case CDISASM_X86_NAME_POP:
        case CDISASM_X86_NAME_CALL:
        case CDISASM_X86_NAME_RET:
        case CDISASM_X86_NAME_JMP:
        case CDISASM_X86_NAME_XCHG:
        case CDISASM_X86_NAME_CDQ:
        case CDISASM_X86_NAME_NOP:
        case CDISASM_X86_NAME_JO:
        case CDISASM_X86_NAME_JNO:
        case CDISASM_X86_NAME_JB:
        case CDISASM_X86_NAME_JAE:
        case CDISASM_X86_NAME_JE:
        case CDISASM_X86_NAME_JNE:
        case CDISASM_X86_NAME_JBE:
        case CDISASM_X86_NAME_JA:
        case CDISASM_X86_NAME_JS:
        case CDISASM_X86_NAME_JNS:
        case CDISASM_X86_NAME_JP:
        case CDISASM_X86_NAME_JNP:
        case CDISASM_X86_NAME_JL:
        case CDISASM_X86_NAME_JGE:
        case CDISASM_X86_NAME_JLE:
        case CDISASM_X86_NAME_JG:
            break;
        default: return 0;
    }
    for (index = 0u; index < instruction->operand_count; ++index) {
        const cdisasm_x86_operand *operand = &instruction->opcode[index];
        if (operand->type == CDISASM_OPERAND_REGISTER &&
            ((operand->reg >= CDISASM_X86_REG_CR0 && operand->reg <= CDISASM_X86_REG_CR8) || (operand->reg >= CDISASM_X86_REG_DR0 && operand->reg <= CDISASM_X86_REG_DR7)))
            return 0;
    }
    return 1;
}

/* Guest bytes at ip when a whole maximum-length fetch lies in the flat region
 * and no other mapping can answer it; NULL sends the fetch the general way. */
static const uint8_t *xxemul_x86_flat_code(const xxemul *emulator)
{
    uint64_t offset = emulator->x86.ip - emulator->region_address;

    if (emulator->dos_mode || emulator->x86_segmented || emulator->linux_process != NULL) return NULL;
    if (emulator->x86.ip < emulator->region_address || emulator->region_size < 15u || offset > emulator->region_size - 15u) return NULL;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows != NULL && emulator->x86.ip + 15u > XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS &&
        emulator->x86.ip < XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS + XXEMUL_WINDOWS_KUSER_SHARED_SIZE) return NULL;
#endif
    return emulator->region_data + (size_t)offset;
}

#if XXEMUL_ENABLE_MSDOS
static const uint8_t *xxemul_x86_dos_fetch(const xxemul *emulator, uint64_t linear)
{
    uint32_t physical;

    /* A paged fetch can set accessed bits. At a page boundary the general
     * fetch also deals with A20 and real-mode IP wrap. */
    if (!emulator->dos_mode || emulator->win16 || emulator->region_address != 0u ||
        emulator->windows || emulator->linux_process || emulator->memory_hook ||
        (emulator->dos_cr0 & UINT32_C(0x80000000)) != 0u || (linear & 0xfffu) > 0xff1u ||
        ((emulator->dos_cr0 & 1u) == 0u && emulator->x86.ip > 0xfff1u)) return NULL;
    physical = xxemul_x86_dos_a20(emulator, (uint32_t)linear);
    if ((uint64_t)physical + 15u > emulator->region_size ||
        (emulator->vga_planar && physical >= 0xa0000u && physical < 0xb0000u)) return NULL;
    return emulator->region_data + physical;
}
#endif

static int xxemul_x86_same_code(const uint8_t *left, const uint8_t *right, size_t size)
{
    if (size == 15u) {
        uint64_t a[2], b[2];
        memcpy(&a[0], left, 8u);
        memcpy(&a[1], left + 7u, 8u);
        memcpy(&b[0], right, 8u);
        memcpy(&b[1], right + 7u, 8u);
        return ((a[0] ^ b[0]) | (a[1] ^ b[1])) == 0u;
    }
    return memcmp(left, right, size) == 0;
}

/* As above for a whole fetch: an instruction does not depend on the bytes after
 * it, which in a DOS program often are variables. */
static int xxemul_x86_same_instruction(const xxemul_x86_decode_cache_entry *entry, const uint8_t *code)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    if (entry->compared < 8u) {
        uint64_t a, b;
        memcpy(&a, entry->code, 8u);
        memcpy(&b, code, 8u);
        return ((a ^ b) & ((UINT64_C(1) << (entry->compared * 8u)) - 1u)) == 0u;
    }
#endif
    return xxemul_x86_same_code(entry->code, code, entry->compared);
}

/* The result is either *storage or the decode cache entry itself, so the
 * common cached path copies nothing. It stays valid for the current step. */
static void xxemul_x86_multiply_u64(uint64_t left, uint64_t right, uint64_t *low, uint64_t *high);
#if XXEMUL_ENABLE_MSDOS
static uint8_t xxemul_x86_dos_pic_irr(const xxemul *emulator);
static uint8_t xxemul_x86_dos_pic_isr(const xxemul *emulator);

/* These ports neither read the elapsed device clocks nor start a timer. */
static int xxemul_x86_dos_read_controller(xxemul *emulator, uint16_t port, uint8_t *value)
{
    switch (port) {
        case 0x92u: *value = emulator->dos_port_92; return 1;
        case 0x20u: *value = emulator->dos_pic_master_read_isr ? xxemul_x86_dos_pic_isr(emulator) : xxemul_x86_dos_pic_irr(emulator); return 1;
        case 0xa0u: *value = 0u; return 1;
        case 0x21u: *value = emulator->dos_pic_master_mask; return 1;
        case 0xa1u: *value = emulator->dos_pic_slave_mask; return 1;
        case 0x64u: *value = (uint8_t)(emulator->dos_kbc_data_ready || emulator->dos_keyboard.count ? 1u : 0u); return 1;
        case 0x60u: *value = xxemul_dos_keyboard_port_read(emulator); return 1;
        default: return 0;
    }
}
#endif
/* An instruction has two possible places in the decode cache, so that two parts
 * of a loop that share one do not decode each other away. */
static inline size_t xxemul_x86_cache_slot(uint64_t address)
{
    return (size_t)((address ^ (address >> 12u)) & (XXEMUL_X86_DECODE_CACHE_SIZE - 1u));
}

/* The entry of address, or the one of its second place, which then holds another. */
static inline xxemul_x86_decode_cache_entry *xxemul_x86_cached(const xxemul *emulator, uint64_t address, uint64_t ip)
{
    xxemul_x86_decode_cache_entry *entry = &emulator->x86_decode_cache[xxemul_x86_cache_slot(address)];

    if (entry->fetch_address == address && entry->ip == ip && entry->valid) return entry;
    return &emulator->x86_decode_cache[((uint32_t)(address ^ (address >> 32u)) * UINT32_C(0x9e3779b1)) >> 18u];
}

#include "algo/packed128/xxemul_packed128.h"
#include "xxemul_x86_packed128.inc"
#include "xxemul_x86_mmx_state.inc"
static int xxemul_x86_divide_wide(uint64_t high, uint64_t low, uint64_t divisor, int is_signed, uint64_t *quotient, uint64_t *remainder);
#include "xxemul_x86_fast.inc"

static xxemul_status xxemul_x86_decode_current_tracked(xxemul *emulator, cdisasm_x86_instruction *storage, const cdisasm_x86_instruction **result, int *plain, uint32_t *page_fault_error,
                                                      cdisasm_x86_reg_id *xlat_segment)
{
    uint8_t buffer[15];
    const uint8_t *code;
    uint64_t fetch_address;
    size_t available;
    uint32_t decoded_size;
    xxemul_x86_decode_cache_entry *cache_entry = NULL;
    const cdisasm_x86_instruction *instruction = storage;
    xxemul_status status;

    *result = storage;

    if (emulator->dos_mode || emulator->x86_segmented) {
        status = xxemul_x86_dos_address(emulator, XXEMUL_X86_CS, emulator->x86.ip, 1u, &fetch_address);
        if (status != XXEMUL_STATUS_OK) return status;
    } else {
        fetch_address = emulator->x86.ip;
    }
#if XXEMUL_ENABLE_MSDOS
    code = emulator->dos_mode ? xxemul_x86_dos_fetch(emulator, fetch_address) : xxemul_x86_flat_code(emulator);
#else
    code = xxemul_x86_flat_code(emulator);
#endif
    if (code != NULL) {
        available = sizeof(buffer);
        goto fetched;
    }
    code = buffer;
    emulator->x86_fetching = 1;
    for (available = sizeof(buffer); available != 0u; --available) {
        size_t head = available;
        /* Real mode: the bytes after offset FFFFh come from offset 0 of the same segment. */
        if (emulator->dos_mode && (emulator->dos_cr0 & 1u) == 0u && emulator->x86.ip <= 0xffffu && emulator->x86.ip + available > 0x10000u)
            head = (size_t)(0x10000u - emulator->x86.ip);
        status = xxemul_x86_guest_memory_tracked(emulator, fetch_address, buffer, head, 0, page_fault_error);
        if (status == XXEMUL_STATUS_OK && head < available) {
            uint64_t wrapped;
            status = xxemul_x86_dos_address(emulator, XXEMUL_X86_CS, 0u, 1u, &wrapped);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_guest_memory_tracked(emulator, wrapped, buffer + head, available - head, 0, page_fault_error);
        }
        if (status == XXEMUL_STATUS_OK) break;
    }
    emulator->x86_fetching = 0;
    if (available == 0u) return XXEMUL_STATUS_ADDRESS_FAULT;
fetched:
    /* With no external coprocessor, WAIT retires before a following ESC. */
    if (emulator->dos_no_8087 && (emulator->dos_cr0 & 1u) == 0u && code[0] == 0x9bu) available = 1u;
    if (emulator->x86_decode_cache == NULL) {
        emulator->x86_decode_cache = (xxemul_x86_decode_cache_entry *)xx_mem_calloc(1u, XXEMUL_X86_DECODE_CACHE_BYTES);
    }
    if (emulator->x86_decode_cache != NULL) {
        /* The fetch address already contains IP. Mixing in its low bits again
         * aliases adjacent instructions, including both sides of tight loops. */
        cache_entry = xxemul_x86_cached(emulator, fetch_address, emulator->x86.ip);
        if (cache_entry->valid && cache_entry->mode == emulator->mode && cache_entry->ip == emulator->x86.ip && cache_entry->fetch_address == fetch_address &&
            cache_entry->available == available &&
            (available == sizeof(buffer) ? xxemul_x86_same_instruction(cache_entry, code) : xxemul_x86_same_code(cache_entry->code, code, available))) {
            instruction = &cache_entry->instruction;
            *plain = cache_entry->plain;
            goto decoded;
        }
    }
    /* cdisasm owns opcode recognition, prefix legality and instruction size
     * in all three modes. Never manufacture metadata or retry a different
     * byte stream after the decoder rejects the original instruction. */
    decoded_size = cdisasm_x86_decode(emulator->cpu_id, xxemul_x86_cdisasm_mode(emulator), code, available, emulator->x86.ip, &emulator->decode_flags, storage);
    if (decoded_size == 0u) {
        if (emulator->dos_mode && page_fault_error != NULL && available < sizeof(buffer)) {
            uint32_t missing_page_error = UINT32_MAX;
            status = xxemul_x86_guest_memory_tracked(emulator, fetch_address, buffer, available + 1u, 0, &missing_page_error);
            if (status == XXEMUL_STATUS_ADDRESS_FAULT && missing_page_error != UINT32_MAX) {
                *page_fault_error = missing_page_error;
                return status;
            }
        }
        return XXEMUL_STATUS_DECODE_ERROR;
    }
    *plain = xxemul_x86_plain_instruction(storage);
    if (cache_entry != NULL) {
        if (cache_entry->valid && (cache_entry->fetch_address != fetch_address || cache_entry->ip != emulator->x86.ip)) {
            /* Neither place holds this address: take an empty one, or either. */
            xxemul_x86_decode_cache_entry *first = &emulator->x86_decode_cache[xxemul_x86_cache_slot(fetch_address)];
            if (!first->valid || (cache_entry->valid && ((emulator->x86_tsc * UINT64_C(0x9e3779b97f4a7c15)) >> 63u) != 0u)) cache_entry = first;
        }
        cache_entry->ip = emulator->x86.ip;
        cache_entry->fetch_address = fetch_address;
        cache_entry->mode = emulator->mode;
        cache_entry->available = (uint8_t)available;
        memcpy(cache_entry->code, code, available);
        cache_entry->instruction = *storage;
        cache_entry->plain = (uint8_t)*plain;
        /* A WAIT may belong to the x87 instruction behind it, and a Windows
         * loop is recognised by the bytes that follow. */
        cache_entry->compared = (uint8_t)available;
        if (emulator->dos_mode && storage->opcode_size < 8u && memchr(code, 0x9b, storage->opcode_size) == NULL) cache_entry->compared = (uint8_t)storage->opcode_size;
#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16 || XXEMUL_ENABLE_OS2 || XXEMUL_ENABLE_DARWIN
        if (available == sizeof(buffer)) xxemul_x86_fast_translate(emulator, storage, cache_entry->code, &cache_entry->fast);
        else cache_entry->fast.kind = XXEMUL_FAST_NONE;
#endif
        cache_entry->valid = 1u;
    }
decoded:
    *result = instruction;
    /* XLAT has no explicit operand in cdisasm. Its implicit memory lookup
     * still uses the last segment prefix in the decoded instruction. */
    if (xlat_segment && (instruction->opcode_flags & CDISASM_PREFIX_SEGMENT) != 0u && instruction->name_id == CDISASM_X86_NAME_XLATB) {
        for (size_t i = 0; i < instruction->encoding.prefix_size; ++i) {
            switch (code[i]) {
                case 0x26u: *xlat_segment = CDISASM_X86_REG_ES; break;
                case 0x2eu: *xlat_segment = CDISASM_X86_REG_CS; break;
                case 0x36u: *xlat_segment = CDISASM_X86_REG_SS; break;
                case 0x3eu: *xlat_segment = CDISASM_X86_REG_DS; break;
                case 0x64u: *xlat_segment = CDISASM_X86_REG_FS; break;
                case 0x65u: *xlat_segment = CDISASM_X86_REG_GS; break;
                default: break;
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_decode_current(xxemul *emulator, cdisasm_x86_instruction *instruction)
{
    const cdisasm_x86_instruction *result;
    int plain;
    xxemul_status status = xxemul_x86_decode_current_tracked(emulator, instruction, &result, &plain, NULL, NULL);

    if (status == XXEMUL_STATUS_OK && result != instruction) *instruction = *result;
    return status;
}

static xxemul_status xxemul_x86_push_width_tracked(xxemul *emulator, uint64_t value, uint8_t size, uint32_t *page_fault_error)
{
    uint64_t mask = xxemul_x86_stack_mask(emulator);
    uint64_t stack_pointer = (emulator->x86.gpr[XXEMUL_X86_RSP] - size) & mask;
    uint64_t address = stack_pointer;
    xxemul_status status;

    if (emulator->dos_mode || emulator->x86_segmented) {
        status = xxemul_x86_dos_address(emulator, XXEMUL_X86_SS, stack_pointer, size, &address);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    status = xxemul_x86_guest_store_integer_tracked(emulator, address, size, value, page_fault_error);

    if (status == XXEMUL_STATUS_OK) {
        emulator->x86.gpr[XXEMUL_X86_RSP] = stack_pointer;
    }
    return status;
}

static xxemul_status xxemul_x86_push_width(xxemul *emulator, uint64_t value, uint8_t size)
{
    return xxemul_x86_push_width_tracked(emulator, value, size, NULL);
}

static xxemul_status xxemul_x86_pop_width_tracked(xxemul *emulator, uint64_t *value, uint8_t size, uint32_t *page_fault_error)
{
    uint64_t mask = xxemul_x86_stack_mask(emulator);
    uint64_t stack_pointer = emulator->x86.gpr[XXEMUL_X86_RSP] & mask;
    uint64_t address = stack_pointer;
    xxemul_status status;

    if (emulator->dos_mode || emulator->x86_segmented) {
        status = xxemul_x86_dos_address(emulator, XXEMUL_X86_SS, stack_pointer, size, &address);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    status = xxemul_x86_guest_load_integer_tracked(emulator, address, size, value, page_fault_error);

    if (status == XXEMUL_STATUS_OK) {
        emulator->x86.gpr[XXEMUL_X86_RSP] = (stack_pointer + size) & mask;
    }
    return status;
}

static xxemul_status xxemul_x86_pop_width(xxemul *emulator, uint64_t *value, uint8_t size)
{
    return xxemul_x86_pop_width_tracked(emulator, value, size, NULL);
}

#if XXEMUL_ENABLE_MSDOS
static xxemul_status xxemul_x86_dos_outer_retf(xxemul *emulator, uint16_t cs, uint64_t ip, uint8_t width, uint16_t discard, uint32_t *page_fault_error)
{
    uint8_t new_cpl = cs & 3u;
    uint8_t dpl;
    uint64_t sp = 0u, ss = 0u, mask;
    xxemul_x86_segment_cache code, stack;
    xxemul_status status;

    status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_CS, cs, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit, &code);
    if (status != XXEMUL_STATUS_OK) return status;
    dpl = (code.access >> 5u) & 3u;
    if (((code.access & 4u) != 0u ? dpl > new_cpl : dpl != new_cpl) || ip > code.limit) return XXEMUL_STATUS_ADDRESS_FAULT;

    /* A call gate's copied parameters precede the saved caller stack.
     * The instruction also discards those parameters on the restored stack. */
    emulator->x86.gpr[XXEMUL_X86_RSP] = (emulator->x86.gpr[XXEMUL_X86_RSP] + discard) & xxemul_x86_stack_mask(emulator);
    status = xxemul_x86_pop_width_tracked(emulator, &sp, width, page_fault_error);
    if (status == XXEMUL_STATUS_OK) status = xxemul_x86_pop_width_tracked(emulator, &ss, width, page_fault_error);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_SS, (uint16_t)ss, emulator->dos_ldtr_selector, emulator->dos_ldtr_base,
                                           emulator->dos_ldtr_limit, &stack);
    if (status != XXEMUL_STATUS_OK) return status;
    if ((ss & 3u) != new_cpl || ((stack.access >> 5u) & 3u) != new_cpl) return XXEMUL_STATUS_ADDRESS_FAULT;

    mask = (stack.flags & 4u) != 0u ? UINT32_MAX : UINT16_MAX;
    emulator->x86.gpr[XXEMUL_X86_RSP] = (sp & ~mask) | ((sp + discard) & mask);
    emulator->x86.segment[XXEMUL_X86_CS] = cs;
    emulator->dos_segments[XXEMUL_X86_CS] = code;
    emulator->x86.segment[XXEMUL_X86_SS] = (uint16_t)ss;
    emulator->dos_segments[XXEMUL_X86_SS] = stack;
    emulator->mode = (code.flags & 4u) != 0u ? XXEMUL_MODE_X86_32 : XXEMUL_MODE_X86_16;
    for (unsigned index = 0u; index < XXEMUL_X86_SEGMENT_COUNT; ++index) {
        xxemul_x86_segment_cache *segment = emulator->dos_segments + index;
        if (index == XXEMUL_X86_CS || index == XXEMUL_X86_SS) continue;
        if (((segment->access >> 5u) & 3u) < new_cpl && (segment->access & 0x0cu) != 0x0cu) {
            *segment = (xxemul_x86_segment_cache){0};
            segment->valid = 1u;
            emulator->x86.segment[index] = 0u;
        }
    }
    return XXEMUL_STATUS_OK;
}
#endif

static xxemul_status xxemul_x86_push(xxemul *emulator, uint64_t value)
{
    return xxemul_x86_push_width(emulator, value, xxemul_x86_mode_size(emulator));
}

static xxemul_status xxemul_x86_pop(xxemul *emulator, uint64_t *value)
{
    return xxemul_x86_pop_width(emulator, value, xxemul_x86_mode_size(emulator));
}

static xxemul_status xxemul_x86_push_real_mode_interrupt_frame(xxemul *emulator, uint64_t return_ip)
{
    uint64_t saved_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    uint64_t mask = xxemul_x86_stack_mask(emulator);
    xxemul_status status;

    /* Check every word before writing the frame. A later word can hit
     * the stack limit even when the first push is valid. */
    for (unsigned index = 1u; index <= 3u; ++index) {
        uint64_t offset = (saved_sp - index * 2u) & mask;
        uint64_t address;
        status = xxemul_x86_dos_address(emulator, XXEMUL_X86_SS, offset, 2u, &address);
        if (status != XXEMUL_STATUS_OK) return status;
        for (unsigned byte = 0u; byte < 2u; ++byte) {
            uint8_t probe;
            status = xxemul_read_memory(emulator, xxemul_x86_dos_a20(emulator, (uint32_t)(address + byte)), &probe, 1u);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }

    status = xxemul_x86_push_width(emulator, emulator->x86.flags, 2u);
    if (status == XXEMUL_STATUS_OK) status = xxemul_x86_push_width(emulator, emulator->x86.segment[XXEMUL_X86_CS], 2u);
    if (status == XXEMUL_STATUS_OK) status = xxemul_x86_push_width(emulator, return_ip, 2u);
    if (status != XXEMUL_STATUS_OK) emulator->x86.gpr[XXEMUL_X86_RSP] = saved_sp;
    return status;
}

static xxemul_status xxemul_x86_dos_fault_interrupt(xxemul *emulator, uint8_t vector, uint64_t resume_ip, uint64_t *target_ip)
{
    if ((emulator->dos_cr0 & 1u) != 0u) {
        /* #DE, #DB, #OF and #UD carry no error code. */
        return xxemul_x86_dos_interrupt_gate(emulator, vector, (uint32_t)resume_ip, XXEMUL_X86_GATE_EXCEPTION, 0u, target_ip);
    }
    {
        uint64_t vector_offset = 0u;
        uint64_t vector_segment = 0u;
        xxemul_status status;
        status = xxemul_load_integer(emulator, (uint64_t)vector * 4u, 2u, &vector_offset);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_load_integer(emulator, (uint64_t)vector * 4u + 2u, 2u, &vector_segment);
        if (status != XXEMUL_STATUS_OK) return status;
        if (vector_offset == 0u && vector_segment == 0u) {
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        status = xxemul_x86_push_real_mode_interrupt_frame(emulator, resume_ip);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)vector_segment);
        if (status != XXEMUL_STATUS_OK) return status;
        emulator->x86.flags &= ~(XXEMUL_X86_FLAG_IF | XXEMUL_X86_FLAG_TF);
        *target_ip = (uint16_t)vector_offset;
        return XXEMUL_STATUS_OK;
    }
}

#if XXEMUL_ENABLE_MSDOS
static uint8_t xxemul_x86_dos_pic_irr(const xxemul *emulator)
{
    uint8_t irr = (uint8_t)(emulator->dos_irq0_pending | (emulator->dos_irq1_pending << 1u));
    if (xxemul_dos_uart_irq3_active(emulator)) irr |= (uint8_t)(1u << 3u);
    if (xxemul_dos_uart_irq4_active(emulator)) irr |= (uint8_t)(1u << 4u);
    if (emulator->dos_sb.irq_pending) irr |= (uint8_t)(1u << (emulator->dos_sb.irq & 7u));
    return irr;
}

static uint8_t xxemul_x86_dos_pic_isr(const xxemul *emulator)
{
    return (uint8_t)(emulator->dos_irq0_in_service | (emulator->dos_irq1_in_service << 1u) |
                     (emulator->dos_irq3_in_service << 3u) | (emulator->dos_irq4_in_service << 4u) |
                     (emulator->dos_sb.irq_in_service << (emulator->dos_sb.irq & 7u)));
}

static void xxemul_x86_dos_pic_eoi(xxemul *emulator, uint8_t value)
{
    /* Fixed priority. A non-specific EOI clears the highest active line. */
    unsigned irq = value & 0x40u ? value & 7u
                   : emulator->dos_irq0_in_service ? 0u
                   : emulator->dos_irq1_in_service ? 1u
                   : emulator->dos_irq3_in_service ? 3u
                   : emulator->dos_irq4_in_service ? 4u : (unsigned)(emulator->dos_sb.irq & 7u);
    if (irq == 0u) emulator->dos_irq0_in_service = 0u;
    else if (irq == 1u) emulator->dos_irq1_in_service = 0u;
    else if (irq == 3u) emulator->dos_irq3_in_service = 0u;
    else if (irq == 4u) emulator->dos_irq4_in_service = 0u;
    else if (irq == (unsigned)(emulator->dos_sb.irq & 7u)) emulator->dos_sb.irq_in_service = 0u;
}

/* An unmasked request is waiting, so the CPU leaves HLT. */
int xxemul_x86_dos_irq_ready(const xxemul *emulator)
{
    return (xxemul_x86_dos_pic_irr(emulator) & (uint8_t)~emulator->dos_pic_master_mask) != 0u;
}

xxemul_status xxemul_x86_dos_dispatch_irqs(xxemul *emulator, xxemul_step_info *info, int completed, int *entered)
{
    if (!emulator || !emulator->dos_mode || emulator->arch != XXEMUL_ARCH_X86) return XXEMUL_STATUS_INVALID_ARGUMENT;
    /* STI and a successful SS load inhibit interrupts until the following
     * instruction has completed. This runs after each completed instruction. */
    if (entered) *entered = 0;
    if (emulator->dos_irq_shadow) {
        if (completed) --emulator->dos_irq_shadow;
        return XXEMUL_STATUS_OK;
    }
    /* A BIOS handler's STI reopens delivery for the next step even if the
     * caller's IF is clear (xxemul_x86_dos_host_thunk sets the one-shot). The
     * window covers a single dispatcher pass, then closes. */
    int bios_window = emulator->dos_bios_irq_window;
    if (completed) emulator->dos_bios_irq_window = 0u;
    if ((!(emulator->x86.flags & XXEMUL_X86_FLAG_IF) && !bios_window) || emulator->dos_irq0_in_service) return XXEMUL_STATUS_OK;
    unsigned pending = xxemul_x86_dos_pic_irr(emulator) & ~emulator->dos_pic_master_mask;
    unsigned irq;
    uint8_t serial_sink = 0u;

    /* RTC periodic/alarm IRQ8 (slave IRQ0, cascaded through master IRQ2). The
     * slave PIC has no modelled IRR; the request is latched in dos_irq8_pending. */
    if (emulator->dos_irq8_pending && !emulator->dos_irq8_in_service && (emulator->dos_cr0 & 1u) == 0u &&
        !(emulator->dos_pic_master_mask & 0x04u) && !(emulator->dos_pic_slave_mask & 0x01u)) {
        uint8_t v8 = (uint8_t)(emulator->dos_pic_slave_offset + 0u);
        uint64_t off8 = 0u, seg8 = 0u, tgt8;
        xxemul_status s8 = xxemul_load_integer(emulator, (uint64_t)v8 * 4u, 2u, &off8);
        if (s8 == XXEMUL_STATUS_OK) s8 = xxemul_load_integer(emulator, (uint64_t)v8 * 4u + 2u, 2u, &seg8);
        if (s8 != XXEMUL_STATUS_OK) return s8;
        if (!off8 && !seg8) { emulator->dos_irq8_pending = 0u; return XXEMUL_STATUS_OK; }
        s8 = xxemul_x86_dos_fault_interrupt(emulator, v8, emulator->x86.ip, &tgt8);
        if (s8 != XXEMUL_STATUS_OK) return s8;
        emulator->x86.ip = tgt8;
        emulator->dos_irq8_pending = 0u;
        emulator->dos_irq8_in_service = 1u;
        if (info) info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + tgt8;
        if (entered) *entered = 1;
        return XXEMUL_STATUS_OK;
    }
    int serial_busy = emulator->dos_irq1_in_service || emulator->dos_irq3_in_service || emulator->dos_irq4_in_service;
    unsigned sb_irq = emulator->dos_sb.irq & 7u;
    if (pending & 1u) irq = 0u;
    else if ((pending & 2u) && !emulator->dos_irq1_in_service && !emulator->dos_kbc_data_ready) irq = 1u;
    else if ((pending & 0x08u) && !serial_busy) irq = 3u; /* COM2/COM4, higher priority than IRQ4 */
    else if ((pending & 0x10u) && !serial_busy) irq = 4u; /* COM1/COM3 */
    else if (emulator->dos_sb.irq_pending && (pending & (1u << sb_irq)) && !emulator->dos_sb.irq_in_service) irq = sb_irq; /* Sound Blaster */
    else return XXEMUL_STATUS_OK;

    /* Serial IRQs are level-driven by the UART, so they have no stored request bit. */
    int sound = irq == sb_irq && irq > 4u;
    uint8_t *request = irq == 0u ? &emulator->dos_irq0_pending
                       : irq == 1u ? &emulator->dos_irq1_pending
                       : sound ? &emulator->dos_sb.irq_pending : &serial_sink;
    uint8_t *in_service = irq == 0u ? &emulator->dos_irq0_in_service
                          : irq == 1u ? &emulator->dos_irq1_in_service
                          : irq == 3u ? &emulator->dos_irq3_in_service
                          : sound ? &emulator->dos_sb.irq_in_service : &emulator->dos_irq4_in_service;
    if (irq == 1u && !emulator->dos_keyboard.count) {
        *request = 0u;
        return XXEMUL_STATUS_OK;
    }
    if ((emulator->dos_cr0 & 1u) != 0u) {
        /* When the DPMI client has installed its own handler for this IRQ's
         * protected-mode vector (INT 31h 0205h or INT 21h 25h), run it through
         * its IDT gate: a client that paces itself from its own timer or
         * keyboard ISR otherwise never sees the request. A vector left at the
         * host default keeps the old behaviour: only the unchanged default
         * real-mode BIOS timer is serviced, and a custom real handler keeps
         * its request pending until real-mode delivery. */
        uint8_t pm_vector = (uint8_t)(emulator->dos_pic_master_offset + irq);
        int pm_default = xxemul_x86_dpmi_default_vector(emulator, pm_vector);
        if (completed && !pm_default) {
            uint64_t pm_target = 0u;
            xxemul_status delivered = xxemul_x86_dos_fault_interrupt(emulator, pm_vector, emulator->x86.ip, &pm_target);
            if (delivered == XXEMUL_STATUS_OK) {
                emulator->x86.ip = pm_target;
                *request = 0u;
                *in_service = 1u;
                if (irq == 1u) xxemul_dos_keyboard_irq_enter(emulator);
                if (info) info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + pm_target;
                if (entered) *entered = 1;
                return XXEMUL_STATUS_OK;
            }
        }
        if (irq == 0u && completed && xxemul_bios_timer_is_default(emulator)) {
            xxemul_bios_service_timer(emulator);
            *request = 0u;
        }
        return XXEMUL_STATUS_OK;
    }
    uint8_t vector = (uint8_t)(emulator->dos_pic_master_offset + irq);
    uint64_t offset, segment, target;
    xxemul_status status = xxemul_load_integer(emulator, (uint64_t)vector * 4u, 2u, &offset);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_load_integer(emulator, (uint64_t)vector * 4u + 2u, 2u, &segment);
    if (status != XXEMUL_STATUS_OK) return status;
    /* An absent vector cannot deliver a pending interrupt to the guest. */
    if (!offset && !segment) {
        *request = 0u;
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_x86_dos_fault_interrupt(emulator, vector, emulator->x86.ip, &target);
    if (status != XXEMUL_STATUS_OK) return status;
    emulator->x86.ip = target;
    *request = 0u;
    *in_service = 1u;
    if (irq == 1u) xxemul_dos_keyboard_irq_enter(emulator);
    if (info) info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + target;
    if (entered) *entered = 1;
    return XXEMUL_STATUS_OK;
}
#endif

static void xxemul_x86_multiply_u64(uint64_t left, uint64_t right, uint64_t *low, uint64_t *high)
{
    uint64_t lo_lo = (uint32_t)left * (uint64_t)(uint32_t)right;
    uint64_t lo_hi = (uint32_t)left * (right >> 32u);
    uint64_t hi_lo = (left >> 32u) * (uint32_t)right;
    uint64_t hi_hi = (left >> 32u) * (right >> 32u);
    uint64_t middle = (lo_lo >> 32u) + (uint32_t)lo_hi + (uint32_t)hi_lo;
    *low = (lo_lo & UINT32_MAX) | (middle << 32u);
    *high = hi_hi + (lo_hi >> 32u) + (hi_lo >> 32u) + (middle >> 32u);
}

static int xxemul_x86_divide_u128(uint64_t high, uint64_t low, uint64_t divisor, uint64_t *quotient, uint64_t *remainder)
{
    unsigned bit;
    if (divisor == 0u || high >= divisor) return 0;
    if (high == 0u) {
        *quotient = low / divisor;
        *remainder = low % divisor;
        return 1;
    }
    *quotient = 0u;
    *remainder = high;
    for (bit = 64u; bit != 0u; --bit) {
        uint64_t carry = *remainder >> 63u;
        *remainder = (*remainder << 1u) | ((low >> (bit - 1u)) & 1u);
        if (carry != 0u || *remainder >= divisor) {
            *remainder -= divisor;
            *quotient |= UINT64_C(1) << (bit - 1u);
        }
    }
    return 1;
}

static int xxemul_x86_divide_wide(uint64_t high, uint64_t low, uint64_t divisor, int is_signed, uint64_t *quotient, uint64_t *remainder)
{
    const int negative_dividend = is_signed && (high >> 63u) != 0u;
    const int negative_divisor = is_signed && (divisor >> 63u) != 0u;

    if (negative_dividend) {
        low = UINT64_C(0) - low;
        high = ~high + (low == 0u ? 1u : 0u);
    }
    if (negative_divisor) divisor = UINT64_C(0) - divisor;
    if (!xxemul_x86_divide_u128(high, low, divisor, quotient, remainder)) return 0;
    if (is_signed) {
        const int negative_quotient = negative_dividend != negative_divisor;
        const uint64_t limit = negative_quotient ? UINT64_C(0x8000000000000000) : UINT64_C(0x7fffffffffffffff);
        if (*quotient > limit) return 0;
        if (negative_quotient) *quotient = UINT64_C(0) - *quotient;
        if (negative_dividend) *remainder = UINT64_C(0) - *remainder;
    }
    return 1;
}

static int xxemul_x86_branch_condition(const xxemul *emulator, cdisasm_x86_name_id name_id)
{
    int cf = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u;
    int pf = (emulator->x86.flags & XXEMUL_X86_FLAG_PF) != 0u;
    int zf = (emulator->x86.flags & XXEMUL_X86_FLAG_ZF) != 0u;
    int sf = (emulator->x86.flags & XXEMUL_X86_FLAG_SF) != 0u;
    int of = (emulator->x86.flags & XXEMUL_X86_FLAG_OF) != 0u;

    switch (name_id) {
        case CDISASM_X86_NAME_JO:
        case CDISASM_X86_NAME_CMOVO:
        case CDISASM_X86_NAME_SETO: return of;
        case CDISASM_X86_NAME_JNO:
        case CDISASM_X86_NAME_CMOVNO:
        case CDISASM_X86_NAME_SETNO: return !of;
        case CDISASM_X86_NAME_JB:
        case CDISASM_X86_NAME_CMOVB:
        case CDISASM_X86_NAME_SETB: return cf;
        case CDISASM_X86_NAME_JAE:
        case CDISASM_X86_NAME_CMOVAE:
        case CDISASM_X86_NAME_SETAE: return !cf;
        case CDISASM_X86_NAME_JE:
        case CDISASM_X86_NAME_CMOVE:
        case CDISASM_X86_NAME_SETE: return zf;
        case CDISASM_X86_NAME_JNE:
        case CDISASM_X86_NAME_CMOVNE:
        case CDISASM_X86_NAME_SETNE: return !zf;
        case CDISASM_X86_NAME_JBE:
        case CDISASM_X86_NAME_CMOVBE:
        case CDISASM_X86_NAME_SETBE: return cf || zf;
        case CDISASM_X86_NAME_JA:
        case CDISASM_X86_NAME_CMOVA:
        case CDISASM_X86_NAME_SETA: return !cf && !zf;
        case CDISASM_X86_NAME_JS:
        case CDISASM_X86_NAME_CMOVS:
        case CDISASM_X86_NAME_SETS: return sf;
        case CDISASM_X86_NAME_JNS:
        case CDISASM_X86_NAME_CMOVNS:
        case CDISASM_X86_NAME_SETNS: return !sf;
        case CDISASM_X86_NAME_JP:
        case CDISASM_X86_NAME_CMOVP:
        case CDISASM_X86_NAME_SETP: return pf;
        case CDISASM_X86_NAME_JNP:
        case CDISASM_X86_NAME_CMOVNP:
        case CDISASM_X86_NAME_SETNP: return !pf;
        case CDISASM_X86_NAME_JL:
        case CDISASM_X86_NAME_CMOVL:
        case CDISASM_X86_NAME_SETL: return sf != of;
        case CDISASM_X86_NAME_JGE:
        case CDISASM_X86_NAME_CMOVGE:
        case CDISASM_X86_NAME_SETGE: return sf == of;
        case CDISASM_X86_NAME_JLE:
        case CDISASM_X86_NAME_CMOVLE:
        case CDISASM_X86_NAME_SETLE: return zf || sf != of;
        case CDISASM_X86_NAME_JG:
        case CDISASM_X86_NAME_CMOVG:
        case CDISASM_X86_NAME_SETG: return !zf && sf == of;
        case CDISASM_X86_NAME_JCXZ: return (emulator->x86.gpr[XXEMUL_X86_RCX] & UINT16_MAX) == 0u;
        case CDISASM_X86_NAME_JECXZ: return (emulator->x86.gpr[XXEMUL_X86_RCX] & UINT32_MAX) == 0u;
        case CDISASM_X86_NAME_JRCXZ: return emulator->x86.gpr[XXEMUL_X86_RCX] == 0u;
        default: return -1;
    }
}

static xxemul_status xxemul_x86_branch_target_tracked(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip, uint64_t *target,
                                                      uint32_t *page_fault_error)
{
    if (target == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (instruction->operand_count == 0u) {
        *target = instruction->branch_target;
        return XXEMUL_STATUS_OK;
    }
    return xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, target, page_fault_error);
}

static xxemul_status xxemul_x86_branch_target(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip, uint64_t *target)
{
    return xxemul_x86_branch_target_tracked(emulator, instruction, next_ip, target, NULL);
}

static xxemul_status xxemul_x86_binary(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip, cdisasm_x86_name_id operation,
                                       uint32_t *page_fault_error)
{
    const cdisasm_x86_operand *destination;
    uint64_t left;
    uint64_t right;
    uint64_t result;
    uint64_t mask;
    uint8_t size;
    xxemul_status status;

    if (instruction->operand_count < 2u) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    destination = &instruction->opcode[0];
    size = destination->size;
    if (size == 0u || size > 8u) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    status = xxemul_x86_read_operand_tracked(emulator, instruction, destination, next_ip, &left, page_fault_error);
    if (status != XXEMUL_STATUS_OK) {
        return status;
    }
    status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[1], next_ip, &right, page_fault_error);
    if (status != XXEMUL_STATUS_OK) {
        return status;
    }
    mask = xxemul_mask_for_size(size);

    switch (operation) {
        case CDISASM_X86_NAME_ADC:
        case CDISASM_X86_NAME_SBB: {
            uint64_t sign = UINT64_C(1) << (size * 8u - 1u);
            uint64_t carry_in = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u ? 1u : 0u;
            int carry_out;
            int overflow;
            left &= mask;
            right &= mask;
            if (operation == CDISASM_X86_NAME_ADC) {
                result = (left + right + carry_in) & mask;
                carry_out = result < left || (carry_in != 0u && result == left);
                overflow = ((~(left ^ right) & (left ^ result)) & (UINT64_C(1) << (size * 8u - 1u))) != 0u;
            } else {
                result = (left - right - carry_in) & mask;
                carry_out = left < right || (carry_in != 0u && left == right);
                overflow = (((left ^ right) & (left ^ result)) & sign) != 0u;
            }
            status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, result);
            if (status != XXEMUL_STATUS_OK) return status;
            emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF);
            if (carry_out) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
            if (overflow) emulator->x86.flags |= XXEMUL_X86_FLAG_OF;
            if (((left ^ right ^ result) & UINT64_C(0x10)) != 0u) {
                emulator->x86.flags |= XXEMUL_X86_FLAG_AF;
            }
            xxemul_x86_set_szp_flags(emulator, result, size);
            return XXEMUL_STATUS_OK;
        }
        case CDISASM_X86_NAME_ADD:
            result = (left + right) & mask;
            status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, result);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_x86_set_add_flags(emulator, left, right, result, size);
            }
            return status;
        case CDISASM_X86_NAME_SUB:
        case CDISASM_X86_NAME_CMP:
            result = (left - right) & mask;
            if (operation == CDISASM_X86_NAME_SUB) {
                status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, result);
                if (status != XXEMUL_STATUS_OK) {
                    return status;
                }
            }
            xxemul_x86_set_sub_flags(emulator, left, right, result, size);
            return XXEMUL_STATUS_OK;
        case CDISASM_X86_NAME_AND:
        case CDISASM_X86_NAME_TEST:
            result = (left & right) & mask;
            if (operation == CDISASM_X86_NAME_AND) {
                status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, result);
                if (status != XXEMUL_STATUS_OK) {
                    return status;
                }
            }
            xxemul_x86_set_logic_flags(emulator, result, size);
            return XXEMUL_STATUS_OK;
        case CDISASM_X86_NAME_OR:
            result = (left | right) & mask;
            status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, result);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_x86_set_logic_flags(emulator, result, size);
            }
            return status;
        case CDISASM_X86_NAME_XOR:
            result = (left ^ right) & mask;
            status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, result);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_x86_set_logic_flags(emulator, result, size);
            }
            return status;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}

static xxemul_status xxemul_x86_shift(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip)
{
    uint64_t value;
    uint64_t count_value;
    uint64_t mask;
    uint64_t sign;
    unsigned bits;
    unsigned count;
    unsigned index;
    int carry = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0;
    int original_sign;
    xxemul_status status;

    if (instruction->operand_count < 2u) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    bits = (unsigned)instruction->opcode[0].size * 8u;
    if (bits < 8u || bits > 64u) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &value);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &count_value);
    if (status != XXEMUL_STATUS_OK) return status;
    count = (unsigned)count_value & (bits == 64u ? 63u : 31u);
    if (instruction->name_id == CDISASM_X86_NAME_ROL || instruction->name_id == CDISASM_X86_NAME_ROR) {
        count %= bits;
    }
    if (count == 0u) {
        /* A 32-bit register destination still performs the architectural
         * zero-extension into the full 64-bit register, even when the
         * masked shift/rotate count is zero.  Flags remain unchanged. */
        if (emulator->mode == XXEMUL_MODE_X86_64 && instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[0].size == 4u) {
            return xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, value & UINT32_MAX);
        }
        return XXEMUL_STATUS_OK;
    }

    mask = xxemul_mask_for_size(instruction->opcode[0].size);
    sign = UINT64_C(1) << (bits - 1u);
    value &= mask;
    original_sign = (value & sign) != 0u;
    /* For RCL/RCR, count is modulo (bits+1) per x86 spec. */
    if (instruction->name_id == CDISASM_X86_NAME_RCL || instruction->name_id == CDISASM_X86_NAME_RCR) {
        count %= bits + 1u;
        if (count == 0u) {
            if (emulator->mode == XXEMUL_MODE_X86_64 && instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[0].size == 4u) {
                return xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, value & UINT32_MAX);
            }
            return XXEMUL_STATUS_OK;
        }
    }
    /* Plain shifts have a closed form; rotates go bit by bit. Counts may exceed
     * the width of 8 and 16-bit operands (at most 31, or 63 for 64 bits). */
    index = 0u;
    if (instruction->name_id == CDISASM_X86_NAME_SHL) {
        carry = count <= bits ? (int)((value >> (bits - count)) & 1u) : 0;
        value = (value << count) & mask;
        index = count;
    } else if (instruction->name_id == CDISASM_X86_NAME_SHR) {
        carry = (int)((value >> (count - 1u)) & 1u);
        value >>= count;
        index = count;
    } else if (instruction->name_id == CDISASM_X86_NAME_SAR) {
        /* Shift the complement of a negative value, so that ones come in. */
        const uint64_t flip = original_sign ? UINT64_MAX : UINT64_C(0);
        const uint64_t wide = original_sign ? value | ~mask : value;
        carry = (int)((((wide ^ flip) >> (count - 1u)) ^ flip) & 1u);
        value = (((wide ^ flip) >> count) ^ flip) & mask;
        index = count;
    }
    for (; index < count; ++index) {
        switch (instruction->name_id) {
            case CDISASM_X86_NAME_SHL:
            case CDISASM_X86_NAME_ROL:
                carry = (value & sign) != 0u;
                value = ((value << 1u) | (instruction->name_id == CDISASM_X86_NAME_ROL ? (uint64_t)carry : UINT64_C(0))) & mask;
                break;
            case CDISASM_X86_NAME_SHR:
            case CDISASM_X86_NAME_ROR:
                carry = (value & 1u) != 0u;
                value = (value >> 1u) | (instruction->name_id == CDISASM_X86_NAME_ROR ? ((uint64_t)carry << (bits - 1u)) : UINT64_C(0));
                break;
            case CDISASM_X86_NAME_SAR:
                carry = (value & 1u) != 0u;
                value = (value >> 1u) | (value & sign);
                break;
            case CDISASM_X86_NAME_RCL: {
                uint64_t old_carry = carry;
                carry = (value & sign) != 0u;
                value = ((value << 1u) | old_carry) & mask;
            } break;
            case CDISASM_X86_NAME_RCR: {
                uint64_t old_carry = carry;
                carry = (value & 1u) != 0u;
                value = (value >> 1u) | (old_carry << (bits - 1u));
            } break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, value);
    if (status != XXEMUL_STATUS_OK) return status;
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | (carry ? XXEMUL_X86_FLAG_CF : 0u);
    if (instruction->name_id == CDISASM_X86_NAME_SHL || instruction->name_id == CDISASM_X86_NAME_SHR || instruction->name_id == CDISASM_X86_NAME_SAR) {
        xxemul_x86_set_szp_flags(emulator, value, instruction->opcode[0].size);
    }
    if (count == 1u) {
        int overflow = 0;
        if (instruction->name_id == CDISASM_X86_NAME_SHL || instruction->name_id == CDISASM_X86_NAME_ROL || instruction->name_id == CDISASM_X86_NAME_RCL) {
            overflow = ((value & sign) != 0u) != carry;
        } else if (instruction->name_id == CDISASM_X86_NAME_SHR) {
            overflow = original_sign;
        } else if (instruction->name_id == CDISASM_X86_NAME_ROR || instruction->name_id == CDISASM_X86_NAME_RCR) {
            overflow = ((value & sign) != 0u) != ((value & (sign >> 1u)) != 0u);
        }
        emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | (overflow ? XXEMUL_X86_FLAG_OF : 0u);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_dos_page_fault(xxemul *emulator, xxemul_status status, uint32_t page_fault_error, uint64_t current_ip, uint64_t *next_ip)
{
    if (status == XXEMUL_STATUS_ADDRESS_FAULT && page_fault_error != UINT32_MAX && emulator->dos_mode && (emulator->dos_cr0 & 1u) != 0u) {
        emulator->dos_pending_page_fault_error = UINT32_MAX;
        return xxemul_x86_dos_interrupt_gate(emulator, 14u, (uint32_t)current_ip, XXEMUL_X86_GATE_EXCEPTION | XXEMUL_X86_GATE_ERROR_CODE, page_fault_error, next_ip);
    }
    return status;
}

#if XXEMUL_ENABLE_MSDOS
xxemul_status xxemul_x86_dispatch_pending_page_fault(xxemul *emulator, xxemul_step_info *info, uint64_t fault_ip)
{
    uint64_t fault_address;
    uint64_t next_ip;
    uint32_t error;
    xxemul_status status;

    if (emulator == NULL || !emulator->dos_mode || (emulator->dos_cr0 & 1u) == 0u || emulator->dos_pending_page_fault_error == UINT32_MAX) {
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    error = emulator->dos_pending_page_fault_error;
    emulator->dos_pending_page_fault_error = UINT32_MAX;
    fault_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + fault_ip;
    status = xxemul_x86_dos_interrupt_gate(emulator, 14u, (uint32_t)fault_ip, XXEMUL_X86_GATE_EXCEPTION | XXEMUL_X86_GATE_ERROR_CODE, error, &next_ip);
    if (status != XXEMUL_STATUS_OK) {
        return status;
    }
    emulator->x86.ip = next_ip;
    emulator->x86.flags |= UINT64_C(2);
    if (info != NULL) {
        info->address = fault_address;
        info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + next_ip;
    }
    return XXEMUL_STATUS_OK;
}
#endif

static xxemul_status xxemul_x86_dos_stack_fault(xxemul *emulator, xxemul_status status, uint32_t page_fault_error, uint64_t original_sp, uint64_t current_ip,
                                                uint64_t *next_ip)
{
    if (status != XXEMUL_STATUS_OK) emulator->x86.gpr[XXEMUL_X86_RSP] = original_sp;
    return xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, next_ip);
}

/* REP MOVS and REP STOS in one block when the whole range lies inside both segments and copying
 * forward cannot read what it just wrote. Returns the number of elements done. */
static uint64_t xxemul_x86_win16_string_block(xxemul *emulator, const cdisasm_x86_instruction *instruction, int moving,
                                              uint8_t size, uint64_t count, uint64_t mask)
{
    uint64_t si = emulator->x86.gpr[XXEMUL_X86_RSI] & mask, di = emulator->x86.gpr[XXEMUL_X86_RDI] & mask;
    uint64_t bytes = count * size, source_address = 0u, target_address;
    uint8_t *source = NULL, *target;
    if (!emulator->win16 || emulator->memory_hook || (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u ||
        bytes > mask - di || (moving && bytes > mask - si) || !emulator->dos_segments[XXEMUL_X86_ES].valid ||
        !xxemul_x86_dos_segment_contains(&emulator->dos_segments[XXEMUL_X86_ES], di, (size_t)bytes)) return 0u;
    target_address = (uint32_t)(emulator->dos_segments[XXEMUL_X86_ES].base + di);
    target = xxemul_x86_win16_memory(emulator, target_address, (size_t)bytes);
    if (!target) return 0u;
    if (moving) {
        uint8_t segment = XXEMUL_X86_DS;
        const cdisasm_x86_operand *operand = &instruction->opcode[1];
        if (operand->segment_reg >= CDISASM_X86_REG_ES && operand->segment_reg <= CDISASM_X86_REG_GS)
            segment = (uint8_t)(operand->segment_reg - CDISASM_X86_REG_ES);
        if (!emulator->dos_segments[segment].valid ||
            !xxemul_x86_dos_segment_contains(&emulator->dos_segments[segment], si, (size_t)bytes)) return 0u;
        source_address = (uint32_t)(emulator->dos_segments[segment].base + si);
        source = xxemul_x86_win16_memory(emulator, source_address, (size_t)bytes);
        if (!source || (target_address > source_address && target_address - source_address < bytes)) return 0u;
        memmove(target, source, (size_t)bytes);
        emulator->x86.gpr[XXEMUL_X86_RSI] = (emulator->x86.gpr[XXEMUL_X86_RSI] & ~mask) | (si + bytes);
    } else {
        if (bytes >= 4096u) emulator->win16_filled_bytes += bytes;
        for (uint64_t at = 0u; at < bytes; ++at) target[at] = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RAX] >> (at % size * 8u));
    }
    emulator->x86.gpr[XXEMUL_X86_RDI] = (emulator->x86.gpr[XXEMUL_X86_RDI] & ~mask) | (di + bytes);
    emulator->x86.gpr[XXEMUL_X86_RCX] = (emulator->x86.gpr[XXEMUL_X86_RCX] & ~mask) | ((emulator->x86.gpr[XXEMUL_X86_RCX] & mask) - count);
    return count;
}

static xxemul_status xxemul_x86_string(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t current_ip, uint64_t *next_ip)
{
    uint8_t element_size;
    uint8_t address_size = xxemul_x86_mode_size(emulator);
    uint64_t address_mask;
    uint64_t count;
    uint64_t iterations;
    uint64_t index;
    uint32_t repeat = instruction->opcode_flags & (CDISASM_PREFIX_EFFECTIVE_REP | CDISASM_PREFIX_EFFECTIVE_REPNE);
    int operation;

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_MOVSB:
            element_size = 1u;
            operation = 0;
            break;
        case CDISASM_X86_NAME_MOVSW:
            element_size = 2u;
            operation = 0;
            break;
        case CDISASM_X86_NAME_MOVSD:
            element_size = 4u;
            operation = 0;
            break;
        case CDISASM_X86_NAME_MOVSQ:
            element_size = 8u;
            operation = 0;
            break;
        case CDISASM_X86_NAME_STOSB:
            element_size = 1u;
            operation = 1;
            break;
        case CDISASM_X86_NAME_STOSW:
            element_size = 2u;
            operation = 1;
            break;
        case CDISASM_X86_NAME_STOSD:
            element_size = 4u;
            operation = 1;
            break;
        case CDISASM_X86_NAME_STOSQ:
            element_size = 8u;
            operation = 1;
            break;
        case CDISASM_X86_NAME_LODSB:
            element_size = 1u;
            operation = 2;
            break;
        case CDISASM_X86_NAME_LODSW:
            element_size = 2u;
            operation = 2;
            break;
        case CDISASM_X86_NAME_LODSD:
            element_size = 4u;
            operation = 2;
            break;
        case CDISASM_X86_NAME_LODSQ:
            element_size = 8u;
            operation = 2;
            break;
        case CDISASM_X86_NAME_CMPSB:
            element_size = 1u;
            operation = 3;
            break;
        case CDISASM_X86_NAME_CMPSW:
            element_size = 2u;
            operation = 3;
            break;
        case CDISASM_X86_NAME_CMPSD:
            element_size = 4u;
            operation = 3;
            break;
        case CDISASM_X86_NAME_CMPSQ:
            element_size = 8u;
            operation = 3;
            break;
        case CDISASM_X86_NAME_SCASB:
            element_size = 1u;
            operation = 4;
            break;
        case CDISASM_X86_NAME_SCASW:
            element_size = 2u;
            operation = 4;
            break;
        case CDISASM_X86_NAME_SCASD:
            element_size = 4u;
            operation = 4;
            break;
        case CDISASM_X86_NAME_SCASQ:
            element_size = 8u;
            operation = 4;
            break;
        case CDISASM_X86_NAME_OUTSB:
            element_size = 1u;
            operation = 5;
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (instruction->operand_count == 0u || (operation <= 1 && instruction->opcode[0].type != CDISASM_OPERAND_MEMORY)) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if ((instruction->opcode_flags & CDISASM_PREFIX_ADDRESS_SIZE) != 0u) {
        address_size = emulator->mode == XXEMUL_MODE_X86_16 ? 4u : emulator->mode == XXEMUL_MODE_X86_32 ? 2u : 4u;
    }
    address_mask = xxemul_mask_for_size(address_size);
    count = repeat != 0u ? emulator->x86.gpr[XXEMUL_X86_RCX] & address_mask : 1u;
    iterations = count > UINT64_C(65536) ? UINT64_C(65536) : count;
    if (repeat != 0u && count > 1u && count == iterations && operation <= 1 &&
        xxemul_x86_win16_string_block(emulator, instruction, operation == 0, element_size, count, address_mask) == count)
        return XXEMUL_STATUS_OK;

    const int reads_source = operation == 0 || operation == 2 || operation == 3 || operation == 5;
    for (index = 0u; index < iterations; ++index) {
        uint64_t source_offset = emulator->x86.gpr[XXEMUL_X86_RSI] & address_mask;
        uint64_t destination_offset = emulator->x86.gpr[XXEMUL_X86_RDI] & address_mask;
        uint64_t source_address = source_offset;
        uint64_t destination_address = destination_offset;
        uint64_t source = 0u;
        uint64_t destination = 0u;
        uint64_t accumulator = emulator->x86.gpr[XXEMUL_X86_RAX] & xxemul_mask_for_size(element_size);
        uint32_t page_fault_error = UINT32_MAX;
        xxemul_status status;

        if (emulator->dos_mode || emulator->x86_segmented) {
            uint8_t source_segment = XXEMUL_X86_DS;
            /* MOVS/LODS put the source memory in operand 1; CMPS puts it in
             * operand 0. LODS operand 0 is AL/AX, and CMPS operand 1 is ES:DI. */
            const cdisasm_x86_operand *source_operand = &instruction->opcode[operation == 3 ? 0 : 1];
            if (source_operand->segment_reg >= CDISASM_X86_REG_ES && source_operand->segment_reg <= CDISASM_X86_REG_GS) {
                source_segment = (uint8_t)(source_operand->segment_reg - CDISASM_X86_REG_ES);
            }
            if (reads_source) {
                status = xxemul_x86_dos_address(emulator, source_segment, source_offset, element_size, &source_address);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            if (operation != 2 && operation != 5) {
                status = xxemul_x86_dos_address(emulator, XXEMUL_X86_ES, destination_offset, element_size, &destination_address);
                if (status != XXEMUL_STATUS_OK) return status;
            }
        } else if (reads_source) {
            const cdisasm_x86_operand *source_operand = &instruction->opcode[operation == 3 ? 0 : 1];
            source_address = xxemul_x86_flat_segment_address(emulator, source_operand, source_offset);
        }
        if (reads_source) {
            status = xxemul_x86_guest_load_integer_tracked(emulator, source_address, element_size, &source, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) return xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, next_ip);
        }
        if (operation == 3 || operation == 4) {
            status = xxemul_x86_guest_load_integer_tracked(emulator, destination_address, element_size, &destination, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) return xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, next_ip);
        }
        if (operation == 0 || operation == 1) {
            status = xxemul_x86_guest_store_integer_tracked(emulator, destination_address, element_size, operation == 0 ? source : accumulator, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) return xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, next_ip);
        } else if (operation == 2) {
            uint64_t mask = xxemul_mask_for_size(element_size);
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~mask) | source;
            if (element_size == 4u && emulator->mode == XXEMUL_MODE_X86_64) {
                emulator->x86.gpr[XXEMUL_X86_RAX] &= UINT32_MAX;
            }
        } else if (operation == 5) {
            (void)xxemul_vga_port_out(emulator, 0x3c9u, (uint8_t)source);
        } else {
            uint64_t left = operation == 3 ? source : accumulator;
            uint64_t right = destination;
            uint64_t result = (left - right) & xxemul_mask_for_size(element_size);
            xxemul_x86_set_sub_flags(emulator, left, right, result, element_size);
        }
        if (reads_source) {
            uint64_t original = emulator->x86.gpr[XXEMUL_X86_RSI];
            uint64_t updated = (source_offset + ((emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u ? UINT64_C(0) - element_size : (uint64_t)element_size)) & address_mask;
            emulator->x86.gpr[XXEMUL_X86_RSI] = (address_size == 4u && emulator->mode == XXEMUL_MODE_X86_64) ? updated : (original & ~address_mask) | updated;
        }
        if (operation == 0 || operation == 1 || operation == 3 || operation == 4) {
            uint64_t original = emulator->x86.gpr[XXEMUL_X86_RDI];
            uint64_t updated =
                (destination_offset + ((emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u ? UINT64_C(0) - element_size : (uint64_t)element_size)) & address_mask;
            emulator->x86.gpr[XXEMUL_X86_RDI] = (address_size == 4u && emulator->mode == XXEMUL_MODE_X86_64) ? updated : (original & ~address_mask) | updated;
        }
        if (repeat != 0u) {
            --count;
            emulator->x86.gpr[XXEMUL_X86_RCX] = (emulator->x86.gpr[XXEMUL_X86_RCX] & ~address_mask) | (count & address_mask);
            emulator->x86_rep_partial = 1;
            if ((operation == 3 || operation == 4) && count != 0u) {
                int zero = (emulator->x86.flags & XXEMUL_X86_FLAG_ZF) != 0u;
                if (((repeat & CDISASM_PREFIX_EFFECTIVE_REP) != 0u && !zero) || ((repeat & CDISASM_PREFIX_EFFECTIVE_REPNE) != 0u && zero)) {
                    break;
                }
            }
        }
    }
    if (repeat != 0u && count != 0u && index == iterations) {
        *next_ip = current_ip;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_x87_push(xxemul *emulator, double value)
{
    size_t index;
    if (emulator->x87_depth == 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (index = emulator->x87_depth; index != 0u; --index) {
        emulator->x87_stack[index] = emulator->x87_stack[index - 1u];
        emulator->x87_int_val[index] = emulator->x87_int_val[index - 1u];
        emulator->x87_is_int[index] = emulator->x87_is_int[index - 1u];
    }
    emulator->x87_stack[0] = value;
    emulator->x87_int_val[0] = 0;
    emulator->x87_is_int[0] = 0;
    ++emulator->x87_depth;
    emulator->x87_top = (uint8_t)((emulator->x87_top - 1u) & 7u);
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x87_push_int(xxemul *emulator, uint64_t int_val, uint8_t size)
{
    size_t index;
    uint64_t sign_ext = xxemul_sign_extend(int_val, size);
    if (emulator->x87_depth == 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (index = emulator->x87_depth; index != 0u; --index) {
        emulator->x87_stack[index] = emulator->x87_stack[index - 1u];
        emulator->x87_int_val[index] = emulator->x87_int_val[index - 1u];
        emulator->x87_is_int[index] = emulator->x87_is_int[index - 1u];
    }
    emulator->x87_stack[0] = (double)(int64_t)sign_ext;
    emulator->x87_int_val[0] = sign_ext;
    emulator->x87_is_int[0] = 1;
    ++emulator->x87_depth;
    emulator->x87_top = (uint8_t)((emulator->x87_top - 1u) & 7u);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_x87_pop(xxemul *emulator)
{
    size_t index;
    if (emulator->x87_depth == 0u) {
        emulator->x87_top = (uint8_t)((emulator->x87_top + 1u) & 7u);
        return XXEMUL_STATUS_OK;
    }
    for (index = 1u; index < emulator->x87_depth; ++index) {
        emulator->x87_stack[index - 1u] = emulator->x87_stack[index];
        emulator->x87_int_val[index - 1u] = emulator->x87_int_val[index];
        emulator->x87_is_int[index - 1u] = emulator->x87_is_int[index];
    }
    --emulator->x87_depth;
    emulator->x87_top = (uint8_t)((emulator->x87_top + 1u) & 7u);
    return XXEMUL_STATUS_OK;
}

static inline double xxemul_x87_ieee_value(uint64_t bits, uint8_t size)
{
    double value;
    if (size == 4u) {
        const uint32_t bits32 = (uint32_t)bits;
        float value32;
        memcpy(&value32, &bits32, sizeof(value32));
        return value32;
    }
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static inline double xxemul_x87_stack_value(const xxemul *emulator, unsigned index)
{
    return index < emulator->x87_depth ? emulator->x87_stack[index] : 0.0;
}

static xxemul_status xxemul_x87_read(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_opcode *operand, uint64_t next_ip, double *value,
                                     uint32_t *page_fault_error)
{
    uint64_t bits;
    xxemul_status status;
    if (operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_ST0 && operand->reg <= CDISASM_X86_REG_ST7) {
        *value = xxemul_x87_stack_value(emulator, (unsigned)(operand->reg - CDISASM_X86_REG_ST0));
        return XXEMUL_STATUS_OK;
    }
    if (operand->type != CDISASM_OPERAND_MEMORY || (operand->size != 4u && operand->size != 8u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_x86_read_operand_tracked(emulator, instruction, operand, next_ip, &bits, page_fault_error);
    if (status == XXEMUL_STATUS_OK) *value = xxemul_x87_ieee_value(bits, operand->size);
    return status;
}

static inline int xxemul_x87_pending_exception(const xxemul *emulator)
{
    return (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu) != 0u;
}

static int xxemul_x87_extended_slot(const xxemul *emulator, int writing)
{
    const unsigned physical = writing ? emulator->x87_top : (emulator->x87_top + 7u) & 7u;
    const uint16_t slot = (uint16_t)(3u << (physical * 2u));
    const int empty = (emulator->x87_tags & slot) == slot;
    return empty == writing || xxemul_x87_pending_exception(emulator) ? -1 : (int)physical;
}

static void xxemul_x87_finish_extended(xxemul *emulator, unsigned physical, int writing)
{
    const uint16_t slot = (uint16_t)(3u << (physical * 2u));
    if (writing) {
        emulator->x87_tags |= slot;
        emulator->x87_top = (uint8_t)((physical + 1u) & 7u);
    } else {
        emulator->x87_tags &= (uint16_t)~slot;
        emulator->x87_tags |= xxemul_x87_saved_tags(emulator) & slot;
        emulator->x87_top = (uint8_t)physical;
    }
    emulator->x87_depth = 0u; /* Rebuild the numeric cache only if a later arithmetic instruction needs it. */
}

static xxemul_status xxemul_x87_transfer_extended(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip,
                                                  uint32_t *page_fault_error, int writing)
{
    uint8_t bytes[10];
    const int physical = xxemul_x87_extended_slot(emulator, writing);
    uint64_t address;
    xxemul_status status;

    if (physical < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &address);
    if (status != XXEMUL_STATUS_OK) return status;
    if (writing) memcpy(bytes, emulator->x87_raw[physical], sizeof(bytes));
    status = xxemul_x86_guest_memory_tracked(emulator, address, bytes, sizeof(bytes), writing, page_fault_error);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!writing) memcpy(emulator->x87_raw[physical], bytes, sizeof(bytes));
    xxemul_x87_finish_extended(emulator, (unsigned)physical, writing);
    return XXEMUL_STATUS_OK;
}

static uint64_t xxemul_x87_raw_significand(const uint8_t raw[10])
{
    uint64_t significand = 0;
    for (unsigned byte = 0; byte < 8u; ++byte) significand |= (uint64_t)raw[byte] << (byte * 8u);
    return significand;
}

static int xxemul_x87_ieee_store_bits(const xxemul *emulator, unsigned size, uint64_t *bits, uint16_t *new_status,
                                     xxemul_status *status)
{
    unsigned top = emulator->x87_top;
    unsigned tag = (emulator->x87_tags >> (top * 2u)) & 3u;
    const uint8_t *raw = emulator->x87_raw[top];
    uint64_t significand = xxemul_x87_raw_significand(raw);
    unsigned extended_exponent = raw[8] | ((raw[9] & 0x7fu) << 8u);
    if (extended_exponent ? extended_exponent == 0x7fffu || tag != 0u || !(significand >> 63u)
                          : tag != 1u || significand != 0u) return 0;
    if (xxemul_x87_pending_exception(emulator)) {
        *new_status = emulator->x87_status;
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }

    unsigned negative = raw[9] >> 7u;
    unsigned rounding = (emulator->x87_control >> 10u) & 3u;
    unsigned fraction_bits = size == 4u ? 23u : 52u;
    int exponent_limit = size == 4u ? 255 : 2047;
    uint64_t leading = UINT64_C(1) << fraction_bits;
    uint64_t mantissa = 0u;
    int exponent = 0;
    uint16_t exceptions = 0u;
    int round_up = 0;
    if (extended_exponent) {
        exponent = (int)extended_exponent - 0x3fff + (exponent_limit >> 1);
        unsigned discard = 63u - fraction_bits;
        if (exponent <= 0) discard += (unsigned)(1 - exponent);
        uint64_t tail = significand;
        uint64_t half = 0u;
        if (discard < 64u) {
            mantissa = significand >> discard;
            tail = significand & ((UINT64_C(1) << discard) - 1u);
            half = UINT64_C(1) << (discard - 1u);
        } else if (discard == 64u) half = UINT64_C(1) << 63u;
        if (tail) {
            round_up = rounding == 0u ? half && (tail > half || (tail == half && (mantissa & 1u))) :
                       (rounding == 1u && negative) || (rounding == 2u && !negative);
            if (round_up) ++mantissa;
            exceptions = 0x0020u; /* PE */
        }
        if (exponent <= 0) {
            exponent = mantissa == leading ? 1 : 0;
            if (tail && !exponent) exceptions |= 0x0010u;
        } else if (mantissa == (leading << 1u)) {
            mantissa >>= 1u;
            ++exponent;
        }
        if (exponent >= exponent_limit) {
            round_up = rounding == 0u || (rounding == 1u && negative) || (rounding == 2u && !negative);
            exponent = round_up ? exponent_limit : exponent_limit - 1;
            mantissa = round_up ? 0u : leading - 1u;
            exceptions = 0x0028u; /* OE and PE */
        }
    }

    uint16_t unmasked = exceptions & (uint16_t)~emulator->x87_control & 0x003fu;
    *new_status = (emulator->x87_status & UINT16_C(0xfdff)) | exceptions;
    if (round_up) *new_status |= 0x0200u;
    if (unmasked) *new_status |= 0x8080u;
    if (unmasked & 0x0018u) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    *bits = ((uint64_t)negative << (size * 8u - 1u)) | ((uint64_t)exponent << fraction_bits) | (mantissa & (leading - 1u));
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static void xxemul_x87_finish_ieee_store(xxemul *emulator, uint16_t new_status, int pop)
{
    emulator->x87_status = new_status;
    if (pop) {
        const unsigned top = emulator->x87_top;
        emulator->x87_tags |= (uint16_t)(3u << (top * 2u));
        emulator->x87_top = (uint8_t)((top + 1u) & 7u);
        emulator->x87_depth = 0u;
    }
}

static int xxemul_x87_store_ieee(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip,
                                 uint32_t *page_fault_error, xxemul_status *status)
{
    const cdisasm_opcode *operand = &instruction->opcode[0];
    uint64_t bits;
    uint16_t new_status;
    if (instruction->operand_count != 1u || operand->type != CDISASM_OPERAND_MEMORY || (operand->size != 4u && operand->size != 8u) ||
        !xxemul_x87_ieee_store_bits(emulator, operand->size, &bits, &new_status, status)) return 0;
    if (*status == XXEMUL_STATUS_OK) {
        *status = xxemul_x86_write_operand_tracked(emulator, instruction, operand, next_ip, bits, page_fault_error);
        if (*status == XXEMUL_STATUS_OK) xxemul_x87_finish_ieee_store(emulator, new_status, instruction->name_id == CDISASM_X86_NAME_FSTP);
    } else emulator->x87_status = new_status;
    return 1;
}

static inline uint16_t xxemul_x87_status_word(const xxemul *emulator)
{
    return (uint16_t)((emulator->x87_status & UINT16_C(0xc7ff)) | ((uint16_t)emulator->x87_top << 11u));
}

static void xxemul_x87_exchange(xxemul *emulator, unsigned index)
{
    unsigned top = emulator->x87_top, other = (top + index) & 7u;
    unsigned top_tag, other_tag;
    uint8_t raw[10];

    if (top == other) return;
    top_tag = (emulator->x87_tags >> (top * 2u)) & 3u;
    other_tag = (emulator->x87_tags >> (other * 2u)) & 3u;
    memcpy(raw, emulator->x87_raw[top], sizeof(raw));
    memcpy(emulator->x87_raw[top], emulator->x87_raw[other], sizeof(raw));
    memcpy(emulator->x87_raw[other], raw, sizeof(raw));
    emulator->x87_tags = (uint16_t)((emulator->x87_tags & ~((3u << (top * 2u)) | (3u << (other * 2u)))) |
                                  (other_tag << (top * 2u)) | (top_tag << (other * 2u)));
}

static inline void xxemul_x86_sahf(xxemul *emulator)
{
    const uint64_t mask = XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_ZF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_CF;
    emulator->x86.flags = (emulator->x86.flags & ~mask) | ((emulator->x86.gpr[XXEMUL_X86_RAX] >> 8u) & mask) | UINT64_C(2);
}

static xxemul_status xxemul_x87_compare_registers(xxemul *emulator, unsigned index, int ordered, unsigned pops)
{
    unsigned top = emulator->x87_top;
    unsigned source = (top + index) & 7u;
    uint64_t significands[2];
    unsigned exponents[2];
    unsigned signs[2];
    uint16_t conditions = 0u;
    uint16_t exceptions = 0u;
    int unordered = 0;

    if (xxemul_x87_pending_exception(emulator)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;

    if (((emulator->x87_tags >> (top * 2u)) & 3u) == 3u || ((emulator->x87_tags >> (source * 2u)) & 3u) == 3u) {
        conditions = 0x4500u;
        exceptions = 0x0041u; /* IE and stack fault. */
    } else {
        const unsigned slots[2] = {top, source};
        for (size_t i = 0; i < 2u; ++i) {
            const uint8_t *raw = emulator->x87_raw[slots[i]];
            uint64_t significand = xxemul_x87_raw_significand(raw);
            unsigned exponent = raw[8] | ((raw[9] & 0x7fu) << 8u);
            significands[i] = significand;
            exponents[i] = exponent ? exponent : 1u;
            signs[i] = raw[9] >> 7u;
            if (exponent && !(significand >> 63u)) {
                exceptions |= 1u;
            } else if (exponent == 0x7fffu && significand != (UINT64_C(1) << 63u)) {
                unordered = 1;
                if (ordered || !(significand & (UINT64_C(1) << 62u))) exceptions |= 1u;
            } else if (!exponent && significand && !(significand >> 63u)) {
                exceptions |= 2u;
            }
        }
        if (unordered || (exceptions & 1u)) {
            conditions = 0x4500u;
            exceptions &= 1u;
        } else if ((!significands[0] && !significands[1]) ||
                   (signs[0] == signs[1] && exponents[0] == exponents[1] && significands[0] == significands[1])) {
            conditions = 0x4000u;
        } else {
            int less_magnitude = exponents[0] < exponents[1] ||
                                 (exponents[0] == exponents[1] && significands[0] < significands[1]);
            int less = signs[0] != signs[1] ? signs[0] != 0u : less_magnitude != (signs[0] != 0u);
            if (less) conditions = 0x0100u;
        }
    }

    emulator->x87_status = (emulator->x87_status & UINT16_C(0xfdff)) | exceptions;
    if (exceptions & (uint16_t)~emulator->x87_control & 0x003fu) {
        emulator->x87_status |= 0x8080u;
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    emulator->x87_status = (emulator->x87_status & UINT16_C(0xb8ff)) | conditions;
    if (pops != 0u) {
        emulator->x87_tags |= (uint16_t)(3u << (top * 2u));
        if (pops == 2u) emulator->x87_tags |= (uint16_t)(3u << (source * 2u));
        emulator->x87_top = (uint8_t)((top + pops) & 7u);
        emulator->x87_depth = 0u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x87_compare_stack(xxemul *emulator, const cdisasm_x86_instruction *instruction)
{
    unsigned index = 1u;

    if (instruction->name_id == CDISASM_X86_NAME_FCOMPP || instruction->name_id == CDISASM_X86_NAME_FUCOMPP)
        return xxemul_x87_compare_registers(emulator, index, instruction->name_id == CDISASM_X86_NAME_FCOMPP, 2u);
    if (instruction->operand_count != 0u) {
        const cdisasm_opcode *operand = &instruction->opcode[0];
        if (instruction->operand_count != 1u || operand->type != CDISASM_OPERAND_REGISTER ||
            operand->reg < CDISASM_X86_REG_ST0 || operand->reg > CDISASM_X86_REG_ST7)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        index = (unsigned)(operand->reg - CDISASM_X86_REG_ST0);
    }
    return xxemul_x87_compare_registers(emulator, index, 0, instruction->name_id == CDISASM_X86_NAME_FUCOMP ? 1u : 0u);
}

/* FCOMI, FCOMIP, FUCOMI, FUCOMIP: as the others, but the answer goes to EFLAGS. */
static xxemul_status xxemul_x87_set_compare_flags(xxemul *emulator, cdisasm_x86_name_id name, unsigned index)
{
    const uint16_t before = emulator->x87_status & 0x4500u;
    const int pops = name == CDISASM_X86_NAME_FCOMIP || name == CDISASM_X86_NAME_FUCOMIP;
    uint16_t conditions;
    xxemul_status status;
    status = xxemul_x87_compare_registers(emulator, index, name == CDISASM_X86_NAME_FCOMI || name == CDISASM_X86_NAME_FCOMIP, pops ? 1u : 0u);
    if (status != XXEMUL_STATUS_OK) return status;
    conditions = emulator->x87_status & 0x4500u;
    emulator->x87_status = (uint16_t)((emulator->x87_status & ~0x4500u) | before); /* C0, C2 and C3 keep their values */
    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_ZF);
    if (conditions & 0x0100u) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
    if (conditions & 0x0400u) emulator->x86.flags |= XXEMUL_X86_FLAG_PF;
    if (conditions & 0x4000u) emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x87_compare_flags(xxemul *emulator, const cdisasm_x86_instruction *instruction)
{
    const cdisasm_opcode *operand = &instruction->opcode[instruction->operand_count ? instruction->operand_count - 1u : 0u];
    if (instruction->operand_count == 0u || operand->type != CDISASM_OPERAND_REGISTER || operand->reg < CDISASM_X86_REG_ST0 || operand->reg > CDISASM_X86_REG_ST7)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return xxemul_x87_set_compare_flags(emulator, instruction->name_id, (unsigned)(operand->reg - CDISASM_X86_REG_ST0));
}

/* FCMOVcc: ST0 takes the value of another register, all 80 bits of it. */
static xxemul_status xxemul_x87_conditional_move(xxemul *emulator, const cdisasm_x86_instruction *instruction)
{
    static const uint8_t indefinite[10] = {0, 0, 0, 0, 0, 0, 0, 0xc0, 0xff, 0xff};
    const cdisasm_opcode *operand = &instruction->opcode[instruction->operand_count ? instruction->operand_count - 1u : 0u];
    const uint64_t flags = emulator->x86.flags;
    const unsigned top = emulator->x87_top;
    unsigned source;
    int take;
    if (instruction->operand_count == 0u || operand->type != CDISASM_OPERAND_REGISTER || operand->reg < CDISASM_X86_REG_ST0 || operand->reg > CDISASM_X86_REG_ST7)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (xxemul_x87_pending_exception(emulator)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    source = (top + (unsigned)(operand->reg - CDISASM_X86_REG_ST0)) & 7u;
    switch (instruction->name_id) {
        case CDISASM_X86_NAME_FCMOVB: take = (flags & XXEMUL_X86_FLAG_CF) != 0; break;
        case CDISASM_X86_NAME_FCMOVNB: take = !(flags & XXEMUL_X86_FLAG_CF); break;
        case CDISASM_X86_NAME_FCMOVE: take = (flags & XXEMUL_X86_FLAG_ZF) != 0; break;
        case CDISASM_X86_NAME_FCMOVNE: take = !(flags & XXEMUL_X86_FLAG_ZF); break;
        case CDISASM_X86_NAME_FCMOVBE: take = (flags & (XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_ZF)) != 0; break;
        case CDISASM_X86_NAME_FCMOVNBE: take = !(flags & (XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_ZF)); break;
        case CDISASM_X86_NAME_FCMOVU: take = (flags & XXEMUL_X86_FLAG_PF) != 0; break;
        default: take = !(flags & XXEMUL_X86_FLAG_PF); break;
    }
    emulator->x87_status &= UINT16_C(0xfdff);
    if (((emulator->x87_tags >> (top * 2u)) & 3u) == 3u || ((emulator->x87_tags >> (source * 2u)) & 3u) == 3u) {
        emulator->x87_status |= 0x0041u; /* IE and stack fault */
        if (!(emulator->x87_control & 1u)) {
            emulator->x87_status |= 0x8080u;
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (!take) return XXEMUL_STATUS_OK;
        memcpy(emulator->x87_raw[top], indefinite, sizeof(indefinite));
        emulator->x87_tags = (uint16_t)((emulator->x87_tags & ~(3u << (top * 2u))) | 2u << (top * 2u));
    } else {
        if (!take) return XXEMUL_STATUS_OK;
        if (source != top) memcpy(emulator->x87_raw[top], emulator->x87_raw[source], sizeof(emulator->x87_raw[top]));
        emulator->x87_tags = (uint16_t)((emulator->x87_tags & ~(3u << (top * 2u))) | ((emulator->x87_tags >> (source * 2u)) & 3u) << (top * 2u));
    }
    emulator->x87_depth = 0u; /* the numeric cache is rebuilt when it is needed */
    return XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x87_fbstp(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip,
                                      uint32_t *page_fault_error)
{
    static const uint8_t indefinite[10] = {0, 0, 0, 0, 0, 0, 0, 0xc0, 0xff, 0xff};
    unsigned top = emulator->x87_top;
    unsigned tag_shift = top * 2u;
    const uint8_t *raw = emulator->x87_raw[top];
    uint64_t significand = xxemul_x87_raw_significand(raw);
    unsigned encoded_exponent = raw[8] | ((raw[9] & 0x7fu) << 8u);
    int exponent = (int)encoded_exponent - 0x3fff;
    uint8_t sign = raw[9] & 0x80u;
    uint64_t magnitude = 0u;
    uint16_t exceptions = 0u;
    int round_up = 0;
    uint8_t bytes[10];
    uint64_t address;
    xxemul_status status;

    if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY ||
        instruction->opcode[0].size != 10u || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (((emulator->x87_tags >> tag_shift) & 3u) == 3u) {
        exceptions = 0x0041u; /* IE and stack fault. */
    } else if (exponent >= 60 || (encoded_exponent && !(significand >> 63u))) {
        exceptions = 1u;
    } else {
        /* Round in the raw extended representation so all 18 digits are available. */
        uint64_t fraction = significand;
        uint64_t half = 0u;
        if (exponent >= 0) {
            unsigned shift = 63u - (unsigned)exponent;
            magnitude = significand >> shift;
            fraction = significand & ((UINT64_C(1) << shift) - 1u);
            half = UINT64_C(1) << (shift - 1u);
        } else if (exponent == -1) {
            half = UINT64_C(1) << 63u;
        }
        if (fraction) {
            switch ((emulator->x87_control >> 10u) & 3u) {
                case 0: round_up = half && (fraction > half || (fraction == half && (magnitude & 1u))); break;
                case 1: round_up = sign != 0u; break;
                case 2: round_up = sign == 0u; break;
                default: break;
            }
            if (round_up) ++magnitude;
            exceptions = 0x0020u; /* PE */
        }
        if (magnitude > UINT64_C(999999999999999999)) {
            exceptions = 1u;
            round_up = 0;
        }
    }

    if ((exceptions & 1u) && !(emulator->x87_control & 1u)) {
        emulator->x87_status = (emulator->x87_status & (uint16_t)~0x0200u) | exceptions | 0x8080u;
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (exceptions & 1u) {
        memcpy(bytes, indefinite, sizeof(bytes));
    } else {
        for (size_t i = 0; i < 9u; ++i) {
            bytes[i] = (uint8_t)(magnitude % 10u);
            magnitude /= 10u;
            bytes[i] |= (uint8_t)((magnitude % 10u) << 4u);
            magnitude /= 10u;
        }
        bytes[9] = sign;
    }
    status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &address);
    if (status != XXEMUL_STATUS_OK) return status;
    status = xxemul_x86_guest_memory_tracked(emulator, address, bytes, sizeof(bytes), 1, page_fault_error);
    if (status != XXEMUL_STATUS_OK) return status;
    emulator->x87_status = (emulator->x87_status & (uint16_t)~0x0200u) | exceptions;
    if (round_up) emulator->x87_status |= 0x0200u;
    if (exceptions & (uint16_t)~emulator->x87_control & 0x003fu) emulator->x87_status |= 0x8080u;
    emulator->x87_tags |= (uint16_t)(3u << tag_shift);
    emulator->x87_top = (uint8_t)((top + 1u) & 7u);
    emulator->x87_depth = 0u;
    return XXEMUL_STATUS_OK;
}

static uint64_t xxemul_x87_multiply_significands(uint64_t left, uint64_t right, uint64_t *low)
{
    uint64_t low_product = (uint64_t)(uint32_t)left * (uint32_t)right;
    uint64_t cross1 = (left >> 32u) * (uint32_t)right;
    uint64_t cross2 = (uint64_t)(uint32_t)left * (right >> 32u);
    uint64_t middle = (low_product >> 32u) + (uint32_t)cross1 + (uint64_t)(uint32_t)cross2;
    *low = (middle << 32u) | (uint32_t)low_product;
    return (left >> 32u) * (right >> 32u) + (cross1 >> 32u) + (cross2 >> 32u) + (middle >> 32u);
}

/* Operate on canonical normal values and signed zero without the binary64
 * bridge. Keep the existing path for operand/result classes outside this slice. */
static int xxemul_x87_apply_binary_pop_extended(xxemul *emulator, cdisasm_x86_name_id name, unsigned destination, xxemul_status *status)
{
    static const unsigned precisions[] = {24u, 0u, 53u, 64u};
    unsigned precision = precisions[(emulator->x87_control >> 8u) & 3u];
    if (!precision) return 0;

    unsigned top = emulator->x87_top;
    unsigned dest = (top + destination) & 7u;
    unsigned left_tag = (emulator->x87_tags >> (dest * 2u)) & 3u;
    unsigned right_tag = (emulator->x87_tags >> (top * 2u)) & 3u;
    uint8_t *left = emulator->x87_raw[dest];
    const uint8_t *right = emulator->x87_raw[top];
    uint64_t left_significand = xxemul_x87_raw_significand(left);
    uint64_t right_significand = xxemul_x87_raw_significand(right);
    unsigned left_exponent = left[8] | ((left[9] & 0x7fu) << 8u);
    unsigned right_exponent = right[8] | ((right[9] & 0x7fu) << 8u);
    if ((left_exponent ? left_exponent == 0x7fffu || left_tag != 0u || !(left_significand >> 63u)
                       : left_tag != 1u || left_significand != 0u) ||
        (right_exponent ? right_exponent == 0x7fffu || right_tag != 0u || !(right_significand >> 63u)
                        : right_tag != 1u || right_significand != 0u)) return 0;
    if (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }

    unsigned sign = (left[9] ^ right[9]) & 0x80u;
    uint64_t significand = 0;
    uint64_t high = 0;
    uint64_t low = 0;
    int exponent = 0;
    int inexact = 0;
    int round_up = 0;
    unsigned rounding = (emulator->x87_control >> 10u) & 3u;
    if (name == CDISASM_X86_NAME_FADDP) {
        int left_larger = left_exponent > right_exponent || (left_exponent == right_exponent && left_significand >= right_significand);
        uint64_t larger = left_larger ? left_significand : right_significand;
        uint64_t smaller = left_larger ? right_significand : left_significand;
        uint64_t aligned = 0u;
        exponent = (int)(left_larger ? left_exponent : right_exponent);
        unsigned distance = (unsigned)exponent - (left_larger ? right_exponent : left_exponent);
        int subtract = sign != 0u;
        sign = (left_larger ? left[9] : right[9]) & 0x80u;

        /* Align the smaller significand and retain its discarded tail for rounding. */
        if (!distance) aligned = smaller;
        else if (distance < 64u) {
            aligned = smaller >> distance;
            low = smaller << (64u - distance);
        } else if (distance == 64u) low = smaller;
        else if (distance < 128u) {
            unsigned shift = distance - 64u;
            low = (smaller >> shift) | ((smaller << (64u - shift)) != 0u);
        } else low = smaller != 0u;

        if (subtract) {
            high = larger - aligned - (low != 0u);
            low = 0u - low;
            if (!high && !low) {
                exponent = 0;
                sign = rounding == 1u ? 0x80u : 0u;
            } else {
                while (!(high >> 63u)) {
                    high = (high << 1u) | (low >> 63u);
                    low <<= 1u;
                    --exponent;
                }
            }
        } else {
            high = larger + aligned;
            if (high < larger) {
                low = (high << 63u) | (low >> 1u) | (low & 1u);
                high = (UINT64_C(1) << 63u) | (high >> 1u);
                ++exponent;
            }
        }
    } else if (left_exponent && right_exponent) {
        high = xxemul_x87_multiply_significands(left_significand, right_significand, &low);
        exponent = (int)left_exponent + (int)right_exponent - 0x3fff;
        if (high >> 63u) {
            ++exponent;
        } else {
            high = (high << 1u) | (low >> 63u);
            low <<= 1u;
        }

    }

    if (high) {
        unsigned discard = 64u - precision;
        uint64_t unit = UINT64_C(1) << discard;
        uint64_t fraction = high & (unit - 1u);
        significand = high - fraction;
        inexact = fraction != 0u || low != 0u;
        if (rounding == 0u) {
            uint64_t half = discard ? unit >> 1u : UINT64_C(1) << 63u;
            uint64_t tail = discard ? fraction : low;
            int sticky = discard && low != 0u;
            round_up = tail > half || (tail == half && (sticky || (significand & unit) != 0u));
        } else {
            round_up = inexact && ((rounding == 1u && sign) || (rounding == 2u && !sign));
        }
        if (round_up) {
            significand += unit;
            if (!significand) {
                significand = UINT64_C(1) << 63u;
                ++exponent;
            }
        }
        if (exponent <= 0 || exponent >= 0x7fff) return 0;
    }

    emulator->x87_status &= UINT16_C(0xfdff);
    if (round_up) emulator->x87_status |= 0x0200u;
    if (inexact) {
        emulator->x87_status |= 0x0020u;
        /* A precision exception writes the rounded result and becomes pending. */
        if (!(emulator->x87_control & 0x0020u)) emulator->x87_status |= 0x8080u;
    }
    for (unsigned byte = 0; byte < 8u; ++byte) left[byte] = (uint8_t)(significand >> (byte * 8u));
    left[8] = (uint8_t)exponent;
    left[9] = (uint8_t)(sign | ((unsigned)exponent >> 8u));
    emulator->x87_tags &= (uint16_t)~(3u << (dest * 2u));
    if (!exponent) emulator->x87_tags |= (uint16_t)(1u << (dest * 2u));
    emulator->x87_tags |= (uint16_t)(3u << (top * 2u));
    emulator->x87_top = (uint8_t)((top + 1u) & 7u);
    emulator->x87_depth = 0u;
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static int xxemul_x87_binary_pop_extended(xxemul *emulator, const cdisasm_x86_instruction *instruction, xxemul_status *status)
{
    if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
        instruction->opcode[0].reg < CDISASM_X86_REG_ST0 || instruction->opcode[0].reg > CDISASM_X86_REG_ST7 ||
        instruction->opcode[1].type != CDISASM_OPERAND_REGISTER || instruction->opcode[1].reg != CDISASM_X86_REG_ST0) return 0;
    return xxemul_x87_apply_binary_pop_extended(emulator, instruction->name_id, (unsigned)(instruction->opcode[0].reg - CDISASM_X86_REG_ST0), status);
}

static double xxemul_x87_round_integral(double value, uint16_t control)
{
    switch ((control >> 10u) & 3u) {
        case 0: {
            double integer = trunc(value);
            double fraction = fabs(value - integer);
            if (fraction > 0.5 || (fraction == 0.5 && fmod(integer, 2.0) != 0.0)) return integer + copysign(1.0, value);
            return integer;
        }
        case 1: return floor(value);
        case 2: return ceil(value);
        default: return trunc(value);
    }
}

static uint64_t xxemul_x87_convert_to_integer(xxemul *emulator, double val, size_t size, int truncate_mode)
{
    double rounded;
    if (isnan(val) || isinf(val)) {
        emulator->x87_status |= 0x0001u; /* IE */
        if (size == 2u) return UINT64_C(0x8000);
        if (size == 4u) return UINT64_C(0x80000000);
        return UINT64_C(0x8000000000000000);
    }

    rounded = truncate_mode ? trunc(val) : xxemul_x87_round_integral(val, emulator->x87_control);

    if (size == 2u) {
        if (rounded < -32768.0 || rounded > 32767.0) {
            emulator->x87_status |= 0x0001u; /* IE */
            return UINT64_C(0x8000);
        }
        return (uint16_t)(int16_t)rounded;
    } else if (size == 4u) {
        if (rounded < -2147483648.0 || rounded > 2147483647.0) {
            emulator->x87_status |= 0x0001u; /* IE */
            return UINT64_C(0x80000000);
        }
        return (uint32_t)(int32_t)rounded;
    } else {
        if (rounded < -9223372036854775808.0 || rounded >= 9223372036854775808.0) {
            emulator->x87_status |= 0x0001u; /* IE */
            return UINT64_C(0x8000000000000000);
        }
        return (uint64_t)(int64_t)rounded;
    }
}

static xxemul_status xxemul_x86_read_xmm_operand(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                 uint8_t bytes[16])
{
    uint64_t address;
    xxemul_status status;
    if (operand->size != 16u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_XMM0 && operand->reg <= CDISASM_X86_REG_XMM15) {
        memcpy(bytes, emulator->x86.xmm[operand->reg - CDISASM_X86_REG_XMM0], 16u);
        return XXEMUL_STATUS_OK;
    }
    if (operand->type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_x86_effective_address(emulator, instruction, operand, next_ip, &address);
    return status == XXEMUL_STATUS_OK ? xxemul_x86_guest_memory(emulator, address, bytes, 16u, 0) : status;
}

static xxemul_status xxemul_x86_write_xmm_operand(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand, uint64_t next_ip,
                                                  const uint8_t bytes[16])
{
    uint64_t address;
    xxemul_status status;
    if (operand->size != 16u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_XMM0 && operand->reg <= CDISASM_X86_REG_XMM15) {
        memcpy(emulator->x86.xmm[operand->reg - CDISASM_X86_REG_XMM0], bytes, 16u);
        return XXEMUL_STATUS_OK;
    }
    if (operand->type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_x86_effective_address(emulator, instruction, operand, next_ip, &address);
    return status == XXEMUL_STATUS_OK ? xxemul_x86_guest_memory(emulator, address, (void *)bytes, 16u, 1) : status;
}

static uint64_t xxemul_x87_integer_result(xxemul *emulator, uint8_t size, int truncate_mode)
{
    if (!emulator->x87_is_int[0]) return xxemul_x87_convert_to_integer(emulator, emulator->x87_stack[0], size, truncate_mode);
    return emulator->x87_int_val[0] & xxemul_mask_for_size(size);
}

static uint64_t xxemul_x87_numeric_store_bits(const xxemul *emulator, uint8_t size)
{
    uint64_t bits;
    if (size == 4u) {
        const float value = (float)emulator->x87_stack[0];
        uint32_t bits32;
        memcpy(&bits32, &value, sizeof(bits32));
        return bits32;
    }
    memcpy(&bits, &emulator->x87_stack[0], sizeof(bits));
    return bits;
}

static xxemul_status xxemul_x87_binary_numeric(xxemul *emulator, cdisasm_x86_name_id name, unsigned destination, double operand)
{
    double *const value = &emulator->x87_stack[destination];
    const int pop = name == CDISASM_X86_NAME_FADDP || name == CDISASM_X86_NAME_FMULP || name == CDISASM_X86_NAME_FSUBP ||
                    name == CDISASM_X86_NAME_FSUBRP || name == CDISASM_X86_NAME_FDIVP || name == CDISASM_X86_NAME_FDIVRP;
    switch (name) {
        case CDISASM_X86_NAME_FADD:
        case CDISASM_X86_NAME_FADDP: *value += operand; break;
        case CDISASM_X86_NAME_FMUL:
        case CDISASM_X86_NAME_FMULP: *value *= operand; break;
        case CDISASM_X86_NAME_FSUB:
        case CDISASM_X86_NAME_FSUBP: *value -= operand; break;
        case CDISASM_X86_NAME_FSUBR:
        case CDISASM_X86_NAME_FSUBRP: *value = operand - *value; break;
        case CDISASM_X86_NAME_FDIV:
        case CDISASM_X86_NAME_FDIVP: *value /= operand; break;
        default: *value = operand / *value; break;
    }
    emulator->x87_is_int[destination] = 0u;
    return pop ? xxemul_x87_pop(emulator) : XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_x86_read_xmm_scalar(xxemul *emulator, const cdisasm_x86_instruction *instruction, const cdisasm_x86_operand *operand,
                                                uint64_t next_ip, size_t scalar_size, uint64_t *value)
{
    *value = 0u;
    if (operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_XMM0 && operand->reg <= CDISASM_X86_REG_XMM15) {
        memcpy(value, emulator->x86.xmm[operand->reg - CDISASM_X86_REG_XMM0], scalar_size);
        return XXEMUL_STATUS_OK;
    }
    if (operand->type == CDISASM_OPERAND_MEMORY && operand->size == scalar_size)
        return xxemul_x86_read_operand(emulator, instruction, operand, next_ip, value);
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static int xxemul_x86_is_gpr_operand(const cdisasm_x86_operand *operand)
{
    if (operand->type != CDISASM_OPERAND_REGISTER) return 0;
    if (operand->size == 4u) return operand->reg >= CDISASM_X86_REG_EAX && operand->reg <= CDISASM_X86_REG_R15D;
    if (operand->size == 8u) return operand->reg >= CDISASM_X86_REG_RAX && operand->reg <= CDISASM_X86_REG_R15;
    return 0;
}

static uint64_t xxemul_x86_sse_convert_to_integer(xxemul *emulator, double value, size_t width, int truncate)
{
    double rounded;
    if (isnan(value) || isinf(value)) {
        emulator->x86_mxcsr |= UINT32_C(0x0001); /* IE */
        return width == 4u ? UINT64_C(0x80000000) : UINT64_C(0x8000000000000000);
    }
    if (!truncate) {
        /* MXCSR.RC has the same encoding as the x87 control-word RC field. */
        rounded = xxemul_x87_round_integral(value, (uint16_t)(((emulator->x86_mxcsr >> 13u) & 3u) << 10u));
    } else {
        rounded = trunc(value);
    }
    if (width == 4u) {
        if (rounded < -2147483648.0 || rounded > 2147483647.0) {
            emulator->x86_mxcsr |= UINT32_C(0x0001);
            return UINT64_C(0x80000000);
        }
        return (uint32_t)(int32_t)rounded;
    }
    if (rounded < -9223372036854775808.0 || rounded >= 9223372036854775808.0) {
        emulator->x86_mxcsr |= UINT32_C(0x0001);
        return UINT64_C(0x8000000000000000);
    }
    return (uint64_t)(int64_t)rounded;
}

static xxemul_status xxemul_x86_simd_binary(xxemul *emulator, const cdisasm_x86_instruction *instruction, uint64_t next_ip)
{
    uint8_t op1[16];
    uint8_t op2[16];
    uint8_t res[16];
    const cdisasm_x86_operand *dest_op;
    size_t i;
    xxemul_status status;

    if (instruction->operand_count == 2u) {
        dest_op = &instruction->opcode[0];
        status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, op1);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, op2);
        if (status != XXEMUL_STATUS_OK) return status;
    } else if (instruction->operand_count == 3u) {
        dest_op = &instruction->opcode[0];
        status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, op1);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[2], next_ip, op2);
        if (status != XXEMUL_STATUS_OK) return status;
    } else {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_PACKUSWB:
            for (i = 0u; i < 16u; ++i) {
                const uint8_t *source = i < 8u ? op1 : op2;
                unsigned offset = (unsigned)(i % 8u) * 2u;
                if (source[offset + 1u] & 0x80u) res[i] = 0u;
                else res[i] = source[offset + 1u] ? UINT8_MAX : source[offset];
            }
            break;
        case CDISASM_X86_NAME_PXOR:
        case CDISASM_X86_NAME_VPXOR:
        case CDISASM_X86_NAME_XORPS:
        case CDISASM_X86_NAME_VXORPS:
        case CDISASM_X86_NAME_XORPD:
        case CDISASM_X86_NAME_VXORPD:
            for (i = 0; i < 16; ++i) res[i] = op1[i] ^ op2[i];
            break;
        case CDISASM_X86_NAME_POR:
        case CDISASM_X86_NAME_VPOR:
        case CDISASM_X86_NAME_ORPS:
        case CDISASM_X86_NAME_VORPS:
        case CDISASM_X86_NAME_ORPD:
        case CDISASM_X86_NAME_VORPD:
            for (i = 0; i < 16; ++i) res[i] = op1[i] | op2[i];
            break;
        case CDISASM_X86_NAME_PAND:
        case CDISASM_X86_NAME_VPAND:
        case CDISASM_X86_NAME_ANDPS:
        case CDISASM_X86_NAME_VANDPS:
        case CDISASM_X86_NAME_ANDPD:
        case CDISASM_X86_NAME_VANDPD:
            for (i = 0; i < 16; ++i) res[i] = op1[i] & op2[i];
            break;
        case CDISASM_X86_NAME_PANDN:
        case CDISASM_X86_NAME_VPANDN:
        case CDISASM_X86_NAME_ANDNPS:
        case CDISASM_X86_NAME_VANDNPS:
        case CDISASM_X86_NAME_ANDNPD:
        case CDISASM_X86_NAME_VANDNPD:
            for (i = 0; i < 16; ++i) res[i] = (uint8_t)((~op1[i]) & op2[i]);
            break;
        case CDISASM_X86_NAME_PADDB:
        case CDISASM_X86_NAME_VPADDB:
            for (i = 0; i < 16; ++i) res[i] = (uint8_t)(op1[i] + op2[i]);
            break;
        case CDISASM_X86_NAME_PADDW:
        case CDISASM_X86_NAME_VPADDW:
            for (i = 0; i < 8; ++i) {
                uint16_t a, b;
                memcpy(&a, op1 + i * 2, 2);
                memcpy(&b, op2 + i * 2, 2);
                a += b;
                memcpy(res + i * 2, &a, 2);
            }
            break;
        case CDISASM_X86_NAME_PADDD:
        case CDISASM_X86_NAME_VPADDD:
            for (i = 0; i < 4; ++i) {
                uint32_t a, b;
                memcpy(&a, op1 + i * 4, 4);
                memcpy(&b, op2 + i * 4, 4);
                a += b;
                memcpy(res + i * 4, &a, 4);
            }
            break;
        case CDISASM_X86_NAME_PADDQ:
        case CDISASM_X86_NAME_VPADDQ:
            for (i = 0; i < 2; ++i) {
                uint64_t a, b;
                memcpy(&a, op1 + i * 8, 8);
                memcpy(&b, op2 + i * 8, 8);
                a += b;
                memcpy(res + i * 8, &a, 8);
            }
            break;
        case CDISASM_X86_NAME_PSUBB:
        case CDISASM_X86_NAME_VPSUBB:
            for (i = 0; i < 16; ++i) res[i] = (uint8_t)(op1[i] - op2[i]);
            break;
        case CDISASM_X86_NAME_PSUBW:
        case CDISASM_X86_NAME_VPSUBW:
            for (i = 0; i < 8; ++i) {
                uint16_t a, b;
                memcpy(&a, op1 + i * 2, 2);
                memcpy(&b, op2 + i * 2, 2);
                a -= b;
                memcpy(res + i * 2, &a, 2);
            }
            break;
        case CDISASM_X86_NAME_PSUBD:
        case CDISASM_X86_NAME_VPSUBD:
            for (i = 0; i < 4; ++i) {
                uint32_t a, b;
                memcpy(&a, op1 + i * 4, 4);
                memcpy(&b, op2 + i * 4, 4);
                a -= b;
                memcpy(res + i * 4, &a, 4);
            }
            break;
        case CDISASM_X86_NAME_PSUBQ:
        case CDISASM_X86_NAME_VPSUBQ:
            for (i = 0; i < 2; ++i) {
                uint64_t a, b;
                memcpy(&a, op1 + i * 8, 8);
                memcpy(&b, op2 + i * 8, 8);
                a -= b;
                memcpy(res + i * 8, &a, 8);
            }
            break;
        case CDISASM_X86_NAME_PCMPEQB:
        case CDISASM_X86_NAME_VPCMPEQB:
            for (i = 0; i < 16; ++i) res[i] = (op1[i] == op2[i]) ? 0xff : 0x00;
            break;
        case CDISASM_X86_NAME_PCMPEQW:
        case CDISASM_X86_NAME_VPCMPEQW:
            for (i = 0; i < 8; ++i) {
                uint16_t a, b, r;
                memcpy(&a, op1 + i * 2, 2);
                memcpy(&b, op2 + i * 2, 2);
                r = (a == b) ? 0xffff : 0x0000;
                memcpy(res + i * 2, &r, 2);
            }
            break;
        case CDISASM_X86_NAME_PCMPEQD:
        case CDISASM_X86_NAME_VPCMPEQD:
            for (i = 0; i < 4; ++i) {
                uint32_t a, b, r;
                memcpy(&a, op1 + i * 4, 4);
                memcpy(&b, op2 + i * 4, 4);
                r = (a == b) ? 0xffffffffu : 0x00000000u;
                memcpy(res + i * 4, &r, 4);
            }
            break;
        case CDISASM_X86_NAME_PCMPEQQ:
        case CDISASM_X86_NAME_VPCMPEQQ:
            for (i = 0; i < 2; ++i) {
                uint64_t a, b, r;
                memcpy(&a, op1 + i * 8, 8);
                memcpy(&b, op2 + i * 8, 8);
                r = (a == b) ? UINT64_MAX : 0;
                memcpy(res + i * 8, &r, 8);
            }
            break;
        case CDISASM_X86_NAME_PCMPGTB:
        case CDISASM_X86_NAME_VPCMPGTB:
            for (i = 0; i < 16; ++i) res[i] = ((int8_t)op1[i] > (int8_t)op2[i]) ? 0xff : 0x00;
            break;
        case CDISASM_X86_NAME_PCMPGTW:
        case CDISASM_X86_NAME_VPCMPGTW:
            for (i = 0; i < 8; ++i) {
                int16_t a, b;
                uint16_t r;
                memcpy(&a, op1 + i * 2, 2);
                memcpy(&b, op2 + i * 2, 2);
                r = (a > b) ? 0xffff : 0x0000;
                memcpy(res + i * 2, &r, 2);
            }
            break;
        case CDISASM_X86_NAME_PCMPGTD:
        case CDISASM_X86_NAME_VPCMPGTD:
            for (i = 0; i < 4; ++i) {
                int32_t a, b;
                uint32_t r;
                memcpy(&a, op1 + i * 4, 4);
                memcpy(&b, op2 + i * 4, 4);
                r = (a > b) ? 0xffffffffu : 0x00000000u;
                memcpy(res + i * 4, &r, 4);
            }
            break;
        case CDISASM_X86_NAME_PCMPGTQ:
        case CDISASM_X86_NAME_VPCMPGTQ:
            for (i = 0; i < 2; ++i) {
                int64_t a, b;
                uint64_t r;
                memcpy(&a, op1 + i * 8, 8);
                memcpy(&b, op2 + i * 8, 8);
                r = (a > b) ? UINT64_MAX : 0;
                memcpy(res + i * 8, &r, 8);
            }
            break;
        case CDISASM_X86_NAME_PUNPCKLBW:
        case CDISASM_X86_NAME_VPUNPCKLBW:
            for (i = 0; i < 8; ++i) {
                res[i * 2] = op1[i];
                res[i * 2 + 1] = op2[i];
            }
            break;
        case CDISASM_X86_NAME_PUNPCKHBW:
        case CDISASM_X86_NAME_VPUNPCKHBW:
            for (i = 0; i < 8; ++i) {
                res[i * 2] = op1[8 + i];
                res[i * 2 + 1] = op2[8 + i];
            }
            break;
        case CDISASM_X86_NAME_PUNPCKLWD:
        case CDISASM_X86_NAME_VPUNPCKLWD:
            for (i = 0; i < 4; ++i) {
                memcpy(res + i * 4, op1 + i * 2, 2);
                memcpy(res + i * 4 + 2, op2 + i * 2, 2);
            }
            break;
        case CDISASM_X86_NAME_PUNPCKHWD:
        case CDISASM_X86_NAME_VPUNPCKHWD:
            for (i = 0; i < 4; ++i) {
                memcpy(res + i * 4, op1 + 8 + i * 2, 2);
                memcpy(res + i * 4 + 2, op2 + 8 + i * 2, 2);
            }
            break;
        case CDISASM_X86_NAME_PUNPCKLDQ:
        case CDISASM_X86_NAME_VPUNPCKLDQ:
            memcpy(res, op1, 4);
            memcpy(res + 4, op2, 4);
            memcpy(res + 8, op1 + 4, 4);
            memcpy(res + 12, op2 + 4, 4);
            break;
        case CDISASM_X86_NAME_PUNPCKHDQ:
        case CDISASM_X86_NAME_VPUNPCKHDQ:
            memcpy(res, op1 + 8, 4);
            memcpy(res + 4, op2 + 8, 4);
            memcpy(res + 8, op1 + 12, 4);
            memcpy(res + 12, op2 + 12, 4);
            break;
        case CDISASM_X86_NAME_PUNPCKLQDQ:
        case CDISASM_X86_NAME_VPUNPCKLQDQ:
            memcpy(res, op1, 8);
            memcpy(res + 8, op2, 8);
            break;
        case CDISASM_X86_NAME_PUNPCKHQDQ:
        case CDISASM_X86_NAME_VPUNPCKHQDQ:
            memcpy(res, op1 + 8, 8);
            memcpy(res + 8, op2 + 8, 8);
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }

    return xxemul_x86_write_xmm_operand(emulator, instruction, dest_op, next_ip, res);
}

static xxemul_status xxemul_x86_windows_fault(xxemul *emulator, uint32_t code)
{
    if (emulator->windows) emulator->windows_exception_code = code;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status xxemul_mmx_read(xxemul *e, const cdisasm_x86_instruction *insn, const cdisasm_x86_operand *op, uint64_t next_ip, unsigned width, uint64_t *value,
                                     uint32_t *fault)
{
    if (op->size != width) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (xxemul_mmx_register(op)) {
        *value = xxemul_mmx_bits(e, op->reg - CDISASM_X86_REG_MM0);
        if (width == 4u) *value &= UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (op->type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return xxemul_x86_read_operand_tracked(e, insn, op, next_ip, value, fault);
}

static int32_t xxemul_mmx_signed_word(uint64_t value, unsigned lane)
{
    uint32_t word = (uint32_t)(value >> (lane * 16u)) & 0xffffu;
    return word & 0x8000u ? (int32_t)word - 65536 : (int32_t)word;
}

#include "xxemul_x86_sse_more.inc"

static xxemul_status xxemul_mmx_execute(xxemul *e, const cdisasm_x86_instruction *insn, uint64_t next_ip, uint32_t *fault)
{
    const cdisasm_x86_operand *dest = &insn->opcode[0], *src = &insn->opcode[1];
    uint64_t a, b, result = 0;
    xxemul_status status;
    unsigned i, width;
    if (insn->opcode_flags & CDISASM_PREFIX_LOCK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* Precise #NM/#MF delivery is outside this core's declared FP profile. */
    if (!xxemul_mmx_available(e)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (insn->name_id == CDISASM_X86_NAME_EMMS) {
        if (insn->operand_count != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        xxemul_mmx_empty(e);
        return XXEMUL_STATUS_OK;
    }
    if (insn->operand_count != 2u) return xxemul_x86_sse_more(e, insn, next_ip);
    if (insn->name_id == CDISASM_X86_NAME_MOVD || insn->name_id == CDISASM_X86_NAME_MOVQ) {
        width = insn->name_id == CDISASM_X86_NAME_MOVD ? 4u : 8u;
        if (xxemul_mmx_register(dest) && dest->size == 8u) {
            if (width == 8u && xxemul_mmx_register(src)) {
                status = xxemul_mmx_read(e, insn, src, next_ip, 8u, &result, fault);
            } else if (xxemul_mmx_scalar(src, width)) {
                if (width == 8u && src->type == CDISASM_OPERAND_REGISTER && e->mode != XXEMUL_MODE_X86_64) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = xxemul_x86_read_operand_tracked(e, insn, src, next_ip, &result, fault);
            } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (status != XXEMUL_STATUS_OK) return status;
            if (width == 4u) result &= UINT32_MAX;
            xxemul_mmx_write(e, dest->reg - CDISASM_X86_REG_MM0, result);
            return XXEMUL_STATUS_OK;
        }
        if (!xxemul_mmx_register(src) || src->size != 8u || !xxemul_mmx_scalar(dest, width)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (width == 8u && dest->type == CDISASM_OPERAND_REGISTER && e->mode != XXEMUL_MODE_X86_64) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        result = xxemul_mmx_bits(e, src->reg - CDISASM_X86_REG_MM0);
        status = xxemul_x86_write_operand_tracked(e, insn, dest, next_ip, result, fault);
        if (status == XXEMUL_STATUS_OK) xxemul_mmx_enter(e);
        return status;
    }
    if (!xxemul_mmx_register(dest) || dest->size != 8u) return xxemul_x86_sse_more(e, insn, next_ip);
    a = xxemul_mmx_bits(e, dest->reg - CDISASM_X86_REG_MM0);
    switch (insn->name_id) {
        case CDISASM_X86_NAME_PSLLW:
        case CDISASM_X86_NAME_PSLLD:
        case CDISASM_X86_NAME_PSLLQ:
            if (src->type == CDISASM_OPERAND_IMMEDIATE) b = src->imm & 255u;
            else {
                status = xxemul_mmx_read(e, insn, src, next_ip, 8u, &b, fault);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            width = insn->name_id == CDISASM_X86_NAME_PSLLQ ? 64u : insn->name_id == CDISASM_X86_NAME_PSLLD ? 32u : 16u;
            for (i = 0; b < width && i < 64u; i += width) {
                const uint64_t mask = UINT64_MAX >> (64u - width);
                result |= ((((a >> i) & mask) << (unsigned)b) & mask) << i;
            }
            break;
        case CDISASM_X86_NAME_POR:
        case CDISASM_X86_NAME_PAND:
        case CDISASM_X86_NAME_PANDN:
        case CDISASM_X86_NAME_PADDQ:
        case CDISASM_X86_NAME_PSUBQ:
        case CDISASM_X86_NAME_PMULUDQ:
        case CDISASM_X86_NAME_PUNPCKHDQ:
            status = xxemul_mmx_read(e, insn, src, next_ip, 8u, &b, fault);
            if (status != XXEMUL_STATUS_OK) return status;
            result = insn->name_id == CDISASM_X86_NAME_POR ? a | b : insn->name_id == CDISASM_X86_NAME_PAND ? a & b : insn->name_id == CDISASM_X86_NAME_PANDN ? ~a & b :
                     insn->name_id == CDISASM_X86_NAME_PADDQ ? a + b : insn->name_id == CDISASM_X86_NAME_PSUBQ ? a - b :
                     insn->name_id == CDISASM_X86_NAME_PMULUDQ ? (a & UINT32_MAX) * (b & UINT32_MAX) : (a >> 32) | (b & ~(uint64_t)UINT32_MAX);
            break;
        case CDISASM_X86_NAME_PUNPCKLDQ:
            status = xxemul_mmx_read(e, insn, src, next_ip, src->size, &b, fault);
            if (status != XXEMUL_STATUS_OK) return status;
            result = (a & UINT32_MAX) | b << 32;
            break;
        case CDISASM_X86_NAME_PSRLW:
        case CDISASM_X86_NAME_PSRLQ:
        case CDISASM_X86_NAME_PSRAW:
        case CDISASM_X86_NAME_PSRAD:
            if (src->type == CDISASM_OPERAND_IMMEDIATE && src->size == 1u && src->imm <= 255u) {
                b = src->imm;
            } else {
                status = xxemul_mmx_read(e, insn, src, next_ip, 8u, &b, fault);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            if (insn->name_id == CDISASM_X86_NAME_PSRLQ) result = b >= 64u ? 0u : a >> (unsigned)b;
            else {
                unsigned bits = insn->name_id == CDISASM_X86_NAME_PSRAD ? 32u : 16u;
                uint64_t mask = (UINT64_C(1) << bits) - 1u;
                int arithmetic = insn->name_id != CDISASM_X86_NAME_PSRLW;
                for (i = 0; i < 64u / bits; ++i) {
                    uint64_t lane = (a >> (i * bits)) & mask;
                    int negative = arithmetic && (lane & (UINT64_C(1) << (bits - 1u)));
                    if (b >= bits) lane = negative ? mask : 0u;
                    else if (b != 0u) {
                        lane >>= (unsigned)b;
                        if (negative) lane |= (mask << (bits - (unsigned)b)) & mask;
                    }
                    result |= lane << (i * bits);
                }
            }
            break;
        case CDISASM_X86_NAME_PXOR:
        case CDISASM_X86_NAME_PADDD:
        case CDISASM_X86_NAME_PCMPEQB:
        case CDISASM_X86_NAME_PUNPCKLWD:
        case CDISASM_X86_NAME_PMADDWD:
        case CDISASM_X86_NAME_PADDSW:
        case CDISASM_X86_NAME_PMULHW:
            width = insn->name_id == CDISASM_X86_NAME_PUNPCKLWD ? 4u : 8u;
            status = xxemul_mmx_read(e, insn, src, next_ip, width, &b, fault);
            if (status != XXEMUL_STATUS_OK) return status;
            switch (insn->name_id) {
                case CDISASM_X86_NAME_PXOR: result = a ^ b; break;
                case CDISASM_X86_NAME_PADDD:
                    result = (uint32_t)((uint32_t)a + (uint32_t)b);
                    result |= (uint64_t)(uint32_t)((uint32_t)(a >> 32u) + (uint32_t)(b >> 32u)) << 32u;
                    break;
                case CDISASM_X86_NAME_PCMPEQB:
                    for (i = 0; i < 8u; ++i)
                        if (((a >> (i * 8u)) & 255u) == ((b >> (i * 8u)) & 255u)) result |= UINT64_C(255) << (i * 8u);
                    break;
                case CDISASM_X86_NAME_PUNPCKLWD:
                    for (i = 0; i < 2u; ++i) {
                        result |= ((a >> (i * 16u)) & 0xffffu) << (i * 32u);
                        result |= ((b >> (i * 16u)) & 0xffffu) << (i * 32u + 16u);
                    }
                    break;
                case CDISASM_X86_NAME_PMADDWD:
                    for (i = 0; i < 2u; ++i) {
                        int64_t value = (int64_t)xxemul_mmx_signed_word(a, i * 2u) * xxemul_mmx_signed_word(b, i * 2u) +
                                        (int64_t)xxemul_mmx_signed_word(a, i * 2u + 1u) * xxemul_mmx_signed_word(b, i * 2u + 1u);
                        result |= (uint64_t)(uint32_t)value << (i * 32u);
                    }
                    break;
                case CDISASM_X86_NAME_PADDSW:
                case CDISASM_X86_NAME_PMULHW:
                    for (i = 0; i < 4u; ++i) {
                        int32_t value;
                        uint16_t word;
                        if (insn->name_id == CDISASM_X86_NAME_PADDSW) {
                            value = xxemul_mmx_signed_word(a, i) + xxemul_mmx_signed_word(b, i);
                            if (value > 32767) value = 32767;
                            if (value < -32768) value = -32768;
                            word = (uint16_t)value;
                        } else {
                            value = xxemul_mmx_signed_word(a, i) * xxemul_mmx_signed_word(b, i);
                            word = (uint16_t)((uint32_t)value >> 16u);
                        }
                        result |= (uint64_t)word << (i * 16u);
                    }
                    break;
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        default: return xxemul_x86_sse_more(e, insn, next_ip);
    }
    xxemul_mmx_write(e, dest->reg - CDISASM_X86_REG_MM0, result);
    return XXEMUL_STATUS_OK;
}

/* FLD/FST/FSTP between registers move all 80 bits. Stack faults are left to
 * the numeric path. */
static int xxemul_x87_copy_register(xxemul *emulator, cdisasm_x86_name_id name, unsigned index)
{
    int load = name == CDISASM_X86_NAME_FLD;
    unsigned top = emulator->x87_top;
    unsigned other, source, dest;

    other = (top + index) & 7u;
    source = load ? other : top;
    dest = load ? (top + 7u) & 7u : other;
    if (((emulator->x87_tags >> (source * 2u)) & 3u) == 3u) return 0;
    if (load && ((emulator->x87_tags >> (dest * 2u)) & 3u) != 3u) return 0;
    if (dest != source) {
        unsigned tag = (emulator->x87_tags >> (source * 2u)) & 3u;
        memcpy(emulator->x87_raw[dest], emulator->x87_raw[source], sizeof(emulator->x87_raw[dest]));
        emulator->x87_tags = (uint16_t)((emulator->x87_tags & ~(3u << (dest * 2u))) | (tag << (dest * 2u)));
    }
    if (load) emulator->x87_top = (uint8_t)dest;
    else if (name == CDISASM_X86_NAME_FSTP) {
        emulator->x87_tags |= (uint16_t)(3u << (top * 2u));
        emulator->x87_top = (uint8_t)((top + 1u) & 7u);
    }
    emulator->x87_depth = 0u; /* The numeric cache is rebuilt from the registers. */
    return 1;
}

static int xxemul_x87_move_register(xxemul *emulator, const cdisasm_x86_instruction *instruction, xxemul_status *status)
{
    const cdisasm_opcode *operand = &instruction->opcode[0];
    if (instruction->operand_count != 1u || operand->type != CDISASM_OPERAND_REGISTER ||
        operand->reg < CDISASM_X86_REG_ST0 || operand->reg > CDISASM_X86_REG_ST7 ||
        !xxemul_x87_copy_register(emulator, instruction->name_id, (unsigned)(operand->reg - CDISASM_X86_REG_ST0))) return 0;
    *status = XXEMUL_STATUS_OK;
    return 1;
}

/* FRNDINT: the old 80-bit payload with its fraction must not survive. */
static void xxemul_x87_result(xxemul *emulator, size_t logical)
{
    emulator->x87_tags |= (uint16_t)(3u << (((emulator->x87_top + logical) & 7u) * 2u));
}

/* The functions of one or two stack operands, computed as doubles. An integer
 * in the register file is a number like any other here: x87_stack has its
 * value. An operation that is not valid gives a NaN when the program masks
 * the exception and changes nothing when it does not. */
static xxemul_status xxemul_x87_function(xxemul *emulator, cdisasm_x86_name_id name)
{
    double *stack = emulator->x87_stack;
    const int binary = name == CDISASM_X86_NAME_FPREM || name == CDISASM_X86_NAME_FPREM1 || name == CDISASM_X86_NAME_FPATAN ||
                       name == CDISASM_X86_NAME_FYL2XP1 || name == CDISASM_X86_NAME_FSCALE;
    const double x = stack[0], y = stack[1];
    double value = x, pushed = 0.0;
    int push = 0, pop = 0, invalid = 0;
    if (emulator->x87_depth < (binary ? 2u : 1u)) return XXEMUL_STATUS_OK;
    switch (name) {
        case CDISASM_X86_NAME_FSQRT:
            invalid = x < 0.0;
            value = sqrt(x);
            break;
        case CDISASM_X86_NAME_FSIN:
        case CDISASM_X86_NAME_FCOS:
        case CDISASM_X86_NAME_FSINCOS:
        case CDISASM_X86_NAME_FPTAN:
            emulator->x87_status &= (uint16_t)~0x0400u;
            invalid = isinf(x);
            if (!invalid && fabs(x) >= 9223372036854775808.0) { /* C2: out of range, the operand stays */
                emulator->x87_status |= 0x0400u;
                return XXEMUL_STATUS_OK;
            }
            push = name == CDISASM_X86_NAME_FSINCOS || name == CDISASM_X86_NAME_FPTAN;
            pushed = name == CDISASM_X86_NAME_FSINCOS ? cos(x) : isnan(x) || invalid ? NAN : 1.0;
            value = name == CDISASM_X86_NAME_FPTAN ? tan(x) : name == CDISASM_X86_NAME_FCOS ? cos(x) : sin(x);
            break;
        case CDISASM_X86_NAME_F2XM1: value = expm1(x * 0.69314718055994530942); break;
        case CDISASM_X86_NAME_FXTRACT: { /* the exponent, and above it the significand from 1 to 2 */
            int exponent = 0;
            push = 1;
            pushed = x;
            if (x == 0.0) {
                if (emulator->x87_control & 4u) emulator->x87_status |= 4u;
                value = -INFINITY;
            } else if (!isfinite(x)) value = fabs(x);
            else {
                pushed = 2.0 * frexp(x, &exponent);
                value = exponent - 1;
            }
            break;
        }
        case CDISASM_X86_NAME_FSCALE:
            if (isnan(x) || isnan(y)) value = x + y;
            else {
                invalid = (x == 0.0 && y == INFINITY) || (isinf(x) && y == -INFINITY);
                value = scalbn(x, y >= 4096.0 ? 4096 : y <= -4096.0 ? -4096 : (int)y);
            }
            break;
        case CDISASM_X86_NAME_FPATAN:
            pop = 1;
            value = atan2(y, x);
            break;
        case CDISASM_X86_NAME_FYL2XP1:
            pop = 1;
            invalid = x < -1.0 || (x == 0.0 && isinf(y));
            value = y * (log1p(x) * 1.44269504088896340736);
            break;
        default: { /* FPREM, FPREM1: always the whole reduction, C2 clear; C0, C3, C1 are the low bits of the quotient */
            int quotient = 0;
            emulator->x87_status &= (uint16_t)~0x4700u;
            invalid = !isnan(x) && !isnan(y) && (isinf(x) || y == 0.0);
            if (invalid || isnan(x) || isnan(y)) value = x + y;
            else if (name == CDISASM_X86_NAME_FPREM1) value = remquo(x, y, &quotient);
            else {
                const double wide = fabs(y) * 8.0;
                value = fmod(x, y);
                if (isfinite(y)) quotient = (int)((isinf(wide) ? fabs(x) : fmod(fabs(x), wide)) / fabs(y) - fabs(value) / fabs(y) + 0.5);
            }
            if (quotient < 0) quotient = -quotient;
            emulator->x87_status |= (uint16_t)((quotient & 4 ? 0x0100u : 0u) | (quotient & 2 ? 0x4000u : 0u) | (quotient & 1 ? 0x0200u : 0u));
            break;
        }
    }
    if (invalid) {
        if (!(emulator->x87_control & 1u)) return XXEMUL_STATUS_OK;
        emulator->x87_status |= 1u;
        value = -NAN;
        if (push) pushed = -NAN;
    }
    if (push && emulator->x87_depth == 8u) return XXEMUL_STATUS_OK;
    if (value != x || isnan(value) || pop) {
        stack[pop] = value;
        emulator->x87_is_int[pop] = 0u;
    }
    return pop ? xxemul_x87_pop(emulator) : push ? xxemul_x87_push(emulator, pushed) : XXEMUL_STATUS_OK;
}

static int xxemul_x87_numeric_instruction(const cdisasm_x86_instruction *i)
{
    if ((i->name_id == CDISASM_X86_NAME_FLD || i->name_id == CDISASM_X86_NAME_FSTP) && i->operand_count == 1u &&
        i->opcode[0].type == CDISASM_OPERAND_MEMORY && i->opcode[0].size == 10u) return 0;
    switch (i->name_id) {
        case CDISASM_X86_NAME_FCOM:
        case CDISASM_X86_NAME_FCOMP:
        case CDISASM_X86_NAME_FIADD:
        case CDISASM_X86_NAME_FIMUL:
        case CDISASM_X86_NAME_FISUB:
        case CDISASM_X86_NAME_FISUBR:
        case CDISASM_X86_NAME_FIDIV:
        case CDISASM_X86_NAME_FIDIVR:
        case CDISASM_X86_NAME_FICOM:
        case CDISASM_X86_NAME_FICOMP:
        case CDISASM_X86_NAME_FADD:
        case CDISASM_X86_NAME_FADDP:
        case CDISASM_X86_NAME_FMUL:
        case CDISASM_X86_NAME_FMULP:
        case CDISASM_X86_NAME_FSUB:
        case CDISASM_X86_NAME_FSUBP:
        case CDISASM_X86_NAME_FSUBR:
        case CDISASM_X86_NAME_FSUBRP:
        case CDISASM_X86_NAME_FDIV:
        case CDISASM_X86_NAME_FDIVP:
        case CDISASM_X86_NAME_FDIVR:
        case CDISASM_X86_NAME_FDIVRP:
        case CDISASM_X86_NAME_FLD:
        case CDISASM_X86_NAME_FRNDINT:
        case CDISASM_X86_NAME_FPREM:
        case CDISASM_X86_NAME_FPREM1:
        case CDISASM_X86_NAME_FYL2X:
        case CDISASM_X86_NAME_FYL2XP1:
        case CDISASM_X86_NAME_FSQRT:
        case CDISASM_X86_NAME_FSINCOS:
        case CDISASM_X86_NAME_FSCALE:
        case CDISASM_X86_NAME_FSIN:
        case CDISASM_X86_NAME_FCOS:
        case CDISASM_X86_NAME_F2XM1:
        case CDISASM_X86_NAME_FPTAN:
        case CDISASM_X86_NAME_FPATAN:
        case CDISASM_X86_NAME_FXTRACT:
        case CDISASM_X86_NAME_FLD1:
        case CDISASM_X86_NAME_FLDZ:
        case CDISASM_X86_NAME_FLDPI:
        case CDISASM_X86_NAME_FLDL2E:
        case CDISASM_X86_NAME_FLDL2T:
        case CDISASM_X86_NAME_FLDLG2:
        case CDISASM_X86_NAME_FLDLN2:
        case CDISASM_X86_NAME_FILD:
        case CDISASM_X86_NAME_FIST:
        case CDISASM_X86_NAME_FISTP:
        case CDISASM_X86_NAME_FISTTP: return 1;
        case CDISASM_X86_NAME_FST:
        case CDISASM_X86_NAME_FSTP: return 1;
        default: return 0;
    }
}

void xxemul_x86_reset_x87(xxemul *emulator)
{
    memset(emulator->x87_stack, 0, sizeof(emulator->x87_stack));
    memset(emulator->x87_int_val, 0, sizeof(emulator->x87_int_val));
    memset(emulator->x87_is_int, 0, sizeof(emulator->x87_is_int));
    emulator->x87_depth = emulator->x87_top = 0u;
    emulator->x87_tags = UINT16_C(0xffff);
    emulator->x87_control = 0x037fu;
    emulator->x87_status = 0u;
}


/* Legacy BCD adjust instructions (AAA/AAS/DAA/DAS/AAD/AAM) are valid in
 * 16/32-bit x86, including Win32 guests, and invalid in 64-bit mode.
 * VMProtect 1.x/2.x emits them as opaque predicates, so they must execute
 * instead of reporting an unsupported instruction. */
static int xxemul_x86_bcd_available(const xxemul *emulator)
{
    return emulator->dos_mode || (emulator->arch == XXEMUL_ARCH_X86 && emulator->mode != XXEMUL_MODE_X86_64);
}

xxemul_status xxemul_x86_step(xxemul *emulator, xxemul_step_info *info)
{
    cdisasm_x86_instruction decoded;
    const cdisasm_x86_instruction *instruction;
    cdisasm_x86_reg_id xlat_segment = CDISASM_X86_REG_DS;
    uint64_t current_ip = emulator->x86.ip;
    uint64_t next_ip;
    uint64_t left;
    uint64_t right = 0u;
    uint64_t target;
    uint64_t saved_cf;
    uint64_t original_sp;
    uint8_t size;
    uint32_t page_fault_error = UINT32_MAX;
    int condition;
    int numeric_x87 = 0;
    int plain = 0;
    xxemul_status status;

#if XXEMUL_ENABLE_MSDOS
    int single_step = (emulator->x86.flags & XXEMUL_X86_FLAG_TF) != 0u;
#endif
    emulator->dos_pending_page_fault_error = UINT32_MAX;
#if XXEMUL_ENABLE_MSDOS
    if (xxemul_dpmi_try_transition(emulator, info, &status)) return status;
    if (emulator->dos_mode && emulator->dos_dpmi_prepared && (emulator->dos_cr0 & 1u) == 0u && emulator->x86.segment[XXEMUL_X86_CS] == 0xf000u && current_ip == 0x0200u) {
        status = xxemul_dpmi_enter(emulator);
        if (status == XXEMUL_STATUS_OK && info != NULL) {
            info->address = 0xf0200u;
            info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + emulator->x86.ip;
            info->size = 0u;
            info->instruction_id = 0u;
        }
        return status;
    }
#endif
    status = xxemul_x86_decode_current_tracked(emulator, &decoded, &instruction, &plain, &page_fault_error, &xlat_segment);
    if (status != XXEMUL_STATUS_OK) {
#if XXEMUL_ENABLE_MSDOS
        if (status == XXEMUL_STATUS_DECODE_ERROR && instruction->last_error_id == CDISASM_STATUS_INVALID_INSTRUCTION && emulator->dos_mode &&
            (emulator->dos_cr0 & 1u) == 0u) {
            uint64_t fault_address = emulator->dos_segments[XXEMUL_X86_CS].valid
                                         ? (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + current_ip
                                         : xxemul_dos_physical(emulator, emulator->x86.segment[XXEMUL_X86_CS], (uint16_t)current_ip);
            xxemul_status fault_status = xxemul_x86_dos_fault_interrupt(emulator, 6u, current_ip, &next_ip);
            /* An absent guest handler keeps invalid decoding explicit. */
            if (fault_status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
            if (fault_status != XXEMUL_STATUS_OK) return fault_status;
            emulator->x86.ip = next_ip;
            emulator->x86.flags |= UINT64_C(2);
            if (info != NULL) {
                info->address = fault_address;
                info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + next_ip;
                info->size = 0u;
                info->instruction_id = 0u;
            }
            return XXEMUL_STATUS_OK;
        }
        if (status == XXEMUL_STATUS_ADDRESS_FAULT && page_fault_error != UINT32_MAX && emulator->dos_mode && (emulator->dos_cr0 & 1u) != 0u) {
            uint64_t fault_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + current_ip;

            emulator->dos_pending_page_fault_error = UINT32_MAX;
            status =
                xxemul_x86_dos_interrupt_gate(emulator, 14u, (uint32_t)current_ip, XXEMUL_X86_GATE_EXCEPTION | XXEMUL_X86_GATE_ERROR_CODE, page_fault_error, &next_ip);
            if (status != XXEMUL_STATUS_OK) return status;
            emulator->x86.ip = next_ip;
            emulator->x86.flags |= UINT64_C(2);
            if (info != NULL) {
                info->address = fault_address;
                info->next_address = (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + next_ip;
            }
            return XXEMUL_STATUS_OK;
        }
#endif

        if (emulator->windows && status == XXEMUL_STATUS_DECODE_ERROR && instruction->last_error_id == CDISASM_STATUS_INVALID_INSTRUCTION)
            emulator->windows_exception_code = UINT32_C(0xc000001d);
        return status;
    }
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows && !xxemul_windows_memory_access(emulator->windows, current_ip, instruction->opcode_size, 8u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
#endif
    emulator->dos_pending_page_fault_error = UINT32_MAX;
    next_ip = (current_ip + instruction->opcode_size) & xxemul_x86_address_mask(emulator);
    if (emulator->dos_mode) emulator->dos_call_next_ip = next_ip;
    if (info != NULL) {
        if (emulator->dos_mode || emulator->x86_segmented) (void)xxemul_x86_linear_address(emulator, XXEMUL_X86_CS, current_ip, &info->address);
        else info->address = current_ip; /* flat code has no CS base */
        info->next_address = info->address;
        info->size = instruction->opcode_size;
        info->instruction_id = instruction->name_id;
    }

    if (emulator->windows && !plain) {
        unsigned operand;
        switch (instruction->name_id) {
            case CDISASM_X86_NAME_HLT:
            case CDISASM_X86_NAME_CLI:
            case CDISASM_X86_NAME_STI:
            case CDISASM_X86_NAME_IN:
            case CDISASM_X86_NAME_OUT:
            case CDISASM_X86_NAME_LGDT:
            case CDISASM_X86_NAME_LIDT:
            case CDISASM_X86_NAME_LLDT:
            case CDISASM_X86_NAME_LTR:
            case CDISASM_X86_NAME_LMSW:
            case CDISASM_X86_NAME_CLTS:
            case CDISASM_X86_NAME_INVD:
            case CDISASM_X86_NAME_WBINVD:
            case CDISASM_X86_NAME_RDMSR:
            case CDISASM_X86_NAME_WRMSR: return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000096));
            /* The emulated CPU does not advertise OSXSAVE/XSAVE (CPUID.01H:
             * ECX bit 26/27) or RDRAND (bit 30). Real hardware raises #UD;
             * deliver STATUS_ILLEGAL_INSTRUCTION so a protector's SEH can
             * consume the probe instead of aborting the guest. */
            case CDISASM_X86_NAME_XGETBV:
            case CDISASM_X86_NAME_XSAVE:
            case CDISASM_X86_NAME_XSAVE64:
            case CDISASM_X86_NAME_XRSTOR:
            case CDISASM_X86_NAME_XRSTOR64:
            case CDISASM_X86_NAME_XSAVEOPT:
            case CDISASM_X86_NAME_XSAVEOPT64:
            case CDISASM_X86_NAME_XSAVEC:
            case CDISASM_X86_NAME_XSAVEC64:
            case CDISASM_X86_NAME_XSAVES:
            case CDISASM_X86_NAME_XSAVES64:
            case CDISASM_X86_NAME_XRSTORS:
            case CDISASM_X86_NAME_XRSTORS64:
            case CDISASM_X86_NAME_RDRAND:
            case CDISASM_X86_NAME_RDSEED: return xxemul_x86_windows_fault(emulator, UINT32_C(0xc000001d));
            default: break;
        }
        for (operand = 0; operand < instruction->operand_count; ++operand) {
            const cdisasm_opcode *o = &instruction->opcode[operand];
            if (o->type == CDISASM_OPERAND_REGISTER &&
                ((o->reg >= CDISASM_X86_REG_CR0 && o->reg <= CDISASM_X86_REG_CR8) || (o->reg >= CDISASM_X86_REG_DR0 && o->reg <= CDISASM_X86_REG_DR7)))
                return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000096));
        }
    }
    if (emulator->dos_no_8087 && (emulator->dos_cr0 & 1u) == 0u &&
        (instruction->name_id == CDISASM_X86_NAME_WAIT || cdisasm_instruction_has_x86_group(instruction, CDISASM_X86_GROUP_X87))) {
        status = XXEMUL_STATUS_OK;
        for (unsigned index = 0; index < instruction->operand_count; ++index) {
            if (instruction->opcode[index].type == CDISASM_OPERAND_MEMORY) {
                cdisasm_x86_operand operand = instruction->opcode[index];
                /* The 8086 reads a word to put the operand address on the bus. */
                operand.size = 2u;
                status = xxemul_x86_read_operand(emulator, instruction, &operand, next_ip, &left);
                break;
            }
        }
        goto instruction_complete;
    }
    if (!plain && xxemul_mmx_instruction(instruction)) {
        status = xxemul_mmx_execute(emulator, instruction, next_ip, &page_fault_error);
        status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
        goto instruction_complete;
    }
    if ((instruction->name_id == CDISASM_X86_NAME_FADDP || instruction->name_id == CDISASM_X86_NAME_FMULP) &&
        xxemul_x87_binary_pop_extended(emulator, instruction, &status))
        goto instruction_complete;
    if ((instruction->name_id == CDISASM_X86_NAME_FST || instruction->name_id == CDISASM_X86_NAME_FSTP) &&
        xxemul_x87_store_ieee(emulator, instruction, next_ip, &page_fault_error, &status)) {
        status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
        goto instruction_complete;
    }
    if ((instruction->name_id == CDISASM_X86_NAME_FLD || instruction->name_id == CDISASM_X86_NAME_FST ||
         instruction->name_id == CDISASM_X86_NAME_FSTP) && xxemul_x87_move_register(emulator, instruction, &status))
        goto instruction_complete;
    numeric_x87 = !plain && xxemul_x87_numeric_instruction(instruction);
    if (numeric_x87) {
        status = xxemul_x87_prepare_numeric(emulator);
        if (status != XXEMUL_STATUS_OK) return status;
    }

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_STMXCSR:
        case CDISASM_X86_NAME_LDMXCSR:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (instruction->name_id == CDISASM_X86_NAME_STMXCSR)
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, emulator->x86_mxcsr);
            else {
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
                if (status == XXEMUL_STATUS_OK) {
                    if (right & UINT64_C(0xffff0000)) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000005));
                    emulator->x86_mxcsr = (uint32_t)right;
                }
            }
            break;
        case CDISASM_X86_NAME_FXSAVE:
        case CDISASM_X86_NAME_FXSAVE64:
        case CDISASM_X86_NAME_FXRSTOR:
        case CDISASM_X86_NAME_FXRSTOR64:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t fx[512];
                int save = instruction->name_id == CDISASM_X86_NAME_FXSAVE || instruction->name_id == CDISASM_X86_NAME_FXSAVE64;
                status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &target);
                if (status != XXEMUL_STATUS_OK) break;
                if (target & 15u) {
                    emulator->fault_address = target;
                    emulator->fault_address_valid = 1;
                    emulator->fault_access = save ? 1u : 0u;
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                }
                if (save) {
                    status = xxemul_windows_fxsave(emulator, fx);
                    if (status == XXEMUL_STATUS_OK) status = xxemul_write_memory(emulator, target, fx, 464u);
                } else {
                    status = xxemul_read_memory(emulator, target, fx, sizeof(fx));
                    if (status == XXEMUL_STATUS_OK) status = xxemul_windows_fxrstor(emulator, fx);
                    if (status == XXEMUL_STATUS_INVALID_ARGUMENT) {
                        emulator->fault_address = target;
                        emulator->fault_address_valid = 1;
                        emulator->fault_access = 0u;
                        return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000005));
                    }
                }
            }
            break;
        case CDISASM_X86_NAME_UD0:
        case CDISASM_X86_NAME_UD1:
        case CDISASM_X86_NAME_UD2:
            if (emulator->windows) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc000001d));
            if (!emulator->dos_mode || (emulator->dos_cr0 & 1u) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_dos_fault_interrupt(emulator, 6u, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_IN:
        case CDISASM_X86_NAME_OUT: {
#if XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16
            uint16_t port;
            uint8_t value;
            int input = instruction->name_id == CDISASM_X86_NAME_IN;
            if ((!emulator->dos_mode && !emulator->win16) || instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[input ? 1u : 0u], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            port = (uint16_t)right;
#if XXEMUL_ENABLE_WIN16
            if (emulator->win16) {
                /* Ports without a device read as all ones and ignore writes, as on the real bus. */
                if (instruction->opcode[input ? 0u : 1u].size != 1u) {
                    if (input) status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, UINT32_MAX);
                    break;
                }
                value = 0u;
                if (!input) {
                    status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
                    if (status != XXEMUL_STATUS_OK) return status;
                    value = (uint8_t)right;
                }
                if (!xxemul_win16_cmos_io(emulator->win16, port, input, &value)) value = 0xffu;
                if (input) status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, value);
                break;
            }
#endif
#if XXEMUL_ENABLE_MSDOS
            if (input) {
                uint64_t in_result = 0u;
                if (xxemul_x86_dos_read_controller(emulator, port, &value)) {
                    in_result = value;
                } else if (port == 0x3dau || port == 0x3bau) {
                    in_result = xxemul_vga_status_in(emulator);
                } else if (xxemul_dos_pit0_in(emulator, port, &value) || xxemul_dos_speaker_in(emulator, port, &value) ||
                           xxemul_dos_gameport_in(emulator, port, &value) || xxemul_dos_sb_in(emulator, port, &value) ||
                           xxemul_dos_opl_in(emulator, port, &value) || xxemul_dos_cmos_in(emulator, port, &value) ||
                           xxemul_dos_uart_in(emulator, port, &value)) {
                    in_result = value;
                } else if (port == 0x41u || port == 0x42u) {
                    in_result = ++emulator->dos_pit_counter;
                } else if (xxemul_vga_port_in(emulator, port, &value)) {
                    in_result = value;
                    if (instruction->opcode[0].size >= 2u) {
                        if (!xxemul_vga_port_in(emulator, (uint16_t)(port + 1u), &value)) value = 0xffu;
                        in_result |= (uint64_t)value << 8u;
                    }
                } else {
                    /* Unknown port: return 0xff for byte, 0xffff for word. */
                    in_result = instruction->opcode[0].size == 1u ? 0xffu : 0xffffu;
                }
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, in_result);
            } else {
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
                if (status != XXEMUL_STATUS_OK) return status;
                value = (uint8_t)right;
                if (port == 0x92u) {
                    emulator->dos_port_92 = (uint8_t)right;
                    emulator->dos_kbc_output = (uint8_t)((emulator->dos_kbc_output & ~2u) | (value & 2u));
                } else if (port == 0x21u) {
                    if (emulator->dos_pic_master_stage == 1u) {
                        emulator->dos_pic_master_offset = value & 0xf8u;
                        emulator->dos_pic_master_stage = 2u;
                    } else if (emulator->dos_pic_master_stage == 2u) {
                        emulator->dos_pic_master_stage = emulator->dos_pic_master_icw4 ? 3u : 0u;
                    } else if (emulator->dos_pic_master_stage == 3u) {
                        emulator->dos_pic_master_stage = 0u;
                    } else {
                        emulator->dos_pic_master_mask = value;
                    }
                } else if (port == 0xa1u) {
                    if (emulator->dos_pic_slave_stage == 1u) {
                        emulator->dos_pic_slave_offset = value & 0xf8u;
                        emulator->dos_pic_slave_stage = 2u;
                    } else if (emulator->dos_pic_slave_stage == 2u) {
                        emulator->dos_pic_slave_stage = emulator->dos_pic_slave_icw4 ? 3u : 0u;
                    } else if (emulator->dos_pic_slave_stage == 3u) {
                        emulator->dos_pic_slave_stage = 0u;
                    } else {
                        emulator->dos_pic_slave_mask = value;
                    }
                } else if (port == 0x20u || port == 0xa0u) {
                    if ((value & 0x10u) != 0u) {
                        uint8_t *stage = port == 0x20u ? &emulator->dos_pic_master_stage : &emulator->dos_pic_slave_stage;
                        uint8_t *icw4 = port == 0x20u ? &emulator->dos_pic_master_icw4 : &emulator->dos_pic_slave_icw4;
                        *stage = 1u;
                        *icw4 = value & 1u;
                        if (port == 0x20u) {
                            emulator->dos_irq0_in_service = emulator->dos_irq1_in_service = 0u;
                            emulator->dos_pic_master_read_isr = 0u;
                        }
                    } else if (port == 0x20u) {
                        if (value & 0x20u) xxemul_x86_dos_pic_eoi(emulator, value);
                        else if ((value & 0x0au) == 0x0au) emulator->dos_pic_master_read_isr = value & 1u;
                    } else if (port == 0xa0u && (value & 0x20u)) {
                        emulator->dos_irq8_in_service = 0u; /* slave EOI releases the RTC IRQ */
                    }
                } else if (port == 0x64u) {
                    if (value == 0xd0u) {
                        emulator->dos_kbc_data = emulator->dos_kbc_output;
                        emulator->dos_kbc_data_ready = 1u;
                    } else if (value == 0xaau) {
                        emulator->dos_kbc_data = 0x55u;
                        emulator->dos_kbc_data_ready = 1u;
                    }
                    emulator->dos_kbc_command = value;
                } else if (port == 0x60u) {
                    if (emulator->dos_kbc_command == 0xd1u) {
                        emulator->dos_kbc_output = value;
                        emulator->dos_port_92 = (uint8_t)((emulator->dos_port_92 & ~2u) | (value & 2u));
                        emulator->dos_kbc_command = 0u;
                    }
                } else if (xxemul_vga_port_out(emulator, port, value)) {
                    if (instruction->opcode[1].size >= 2u) {
                        xxemul_vga_port_out(emulator, (uint16_t)(port + 1u), (uint8_t)(right >> 8u));
                    }
                } else if (xxemul_dos_gameport_out(emulator, port, value)) {
                    /* Game adapter one-shots fired. */
                } else if (xxemul_dos_sb_out(emulator, port, value)) {
                    /* Sound Blaster DSP register written. */
                } else if (xxemul_dos_opl_out(emulator, port, value)) {
                    /* AdLib/OPL FM register written. */
                } else if (xxemul_dos_cmos_out(emulator, port, value)) {
                    /* CMOS/RTC index or data register written. */
                } else if (xxemul_dos_uart_out(emulator, port, value)) {
                    /* Serial port register written. */
                } else if (!xxemul_dos_pit0_out(emulator, port, value)) {
                    xxemul_dos_speaker_out(emulator, port, value);
                }
            }
            break;
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        }
        case CDISASM_X86_NAME_INSB:
        case CDISASM_X86_NAME_INSW:
        case CDISASM_X86_NAME_INSD:
        case CDISASM_X86_NAME_OUTSB:
        case CDISASM_X86_NAME_OUTSW:
        case CDISASM_X86_NAME_OUTSD:
            if (!emulator->dos_mode) {
                /* USER-mode IN/OUT is privileged: Windows raises
                 * STATUS_PRIVILEGED_INSTRUCTION, which a protector's SEH
                 * handler can consume (ChinaProtect class). */
                if (emulator->windows) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000096));
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            /* VGA palette uploads also use REP OUTSB. Other string ports retain their legacy behavior. */
            if (instruction->name_id == CDISASM_X86_NAME_OUTSB && (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX] == 0x3c9u) {
                status = xxemul_x86_string(emulator, instruction, current_ip, &next_ip);
            } else {
                status = XXEMUL_STATUS_OK;
            }
            break;
        case CDISASM_X86_NAME_AAA:
            /* ASCII Adjust AL after Addition */
            if (xxemul_x86_bcd_available(emulator)) {
                uint8_t al = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                uint8_t ah = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RAX] >> 8);
                if ((al & 0x0fu) > 9u || (emulator->x86.flags & XXEMUL_X86_FLAG_AF) != 0u) {
                    al = (uint8_t)((al + 6u) & 0x0fu);
                    ++ah;
                    emulator->x86.flags |= XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF;
                } else {
                    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF);
                }
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | al | ((uint16_t)ah << 8);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_AAS:
            /* ASCII Adjust AL after Subtraction */
            if (xxemul_x86_bcd_available(emulator)) {
                uint8_t al = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                uint8_t ah = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RAX] >> 8);
                if ((al & 0x0fu) > 9u || (emulator->x86.flags & XXEMUL_X86_FLAG_AF) != 0u) {
                    al = (uint8_t)((al - 6u) & 0x0fu);
                    --ah;
                    emulator->x86.flags |= XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF;
                } else {
                    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF);
                }
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | al | ((uint16_t)ah << 8);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_DAA:
            /* Decimal Adjust AL after Addition */
            if (xxemul_x86_bcd_available(emulator)) {
                uint8_t al = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                uint8_t old_al = al;
                int cf = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0;
                if ((al & 0x0fu) > 9u || (emulator->x86.flags & XXEMUL_X86_FLAG_AF) != 0u) {
                    al += 6u;
                    emulator->x86.flags |= XXEMUL_X86_FLAG_AF;
                } else {
                    emulator->x86.flags &= ~XXEMUL_X86_FLAG_AF;
                }
                if (old_al > 0x99u || cf) {
                    al += 0x60u;
                    emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                } else {
                    emulator->x86.flags &= ~XXEMUL_X86_FLAG_CF;
                }
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | al;
                xxemul_x86_set_szp_flags(emulator, al, 1u);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_DAS:
            /* Decimal Adjust AL after Subtraction */
            if (xxemul_x86_bcd_available(emulator)) {
                uint8_t al = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                uint8_t old_al = al;
                int cf = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0;
                if ((al & 0x0fu) > 9u || (emulator->x86.flags & XXEMUL_X86_FLAG_AF) != 0u) {
                    al -= 6u;
                    emulator->x86.flags |= XXEMUL_X86_FLAG_AF;
                } else {
                    emulator->x86.flags &= ~XXEMUL_X86_FLAG_AF;
                }
                if (old_al > 0x99u || cf) {
                    al -= 0x60u;
                    emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                } else {
                    emulator->x86.flags &= ~XXEMUL_X86_FLAG_CF;
                }
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | al;
                xxemul_x86_set_szp_flags(emulator, al, 1u);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_AAD:
            /* ASCII Adjust AX before Division: AH * imm + AL -> AL, AH = 0 */
            if (xxemul_x86_bcd_available(emulator)) {
                uint64_t imm = 10u;
                uint8_t al = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                uint8_t ah = (uint8_t)(emulator->x86.gpr[XXEMUL_X86_RAX] >> 8);
                if (instruction->operand_count >= 1u) xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &imm);
                al = (uint8_t)(ah * (uint8_t)imm + al);
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | al;
                xxemul_x86_set_szp_flags(emulator, al, 1u);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_AAM:
            /* ASCII Adjust AX after Multiply: AL / imm -> AH rem -> AL */
            if (xxemul_x86_bcd_available(emulator)) {
                uint64_t imm = 10u;
                uint8_t al = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
                uint8_t ah;
                if (instruction->operand_count >= 1u) xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &imm);
                if ((uint8_t)imm == 0u) {
                    /* AAM 0 raises #DE like DIV; AX and flags stay unchanged. */
                    status = xxemul_x86_dos_fault_interrupt(emulator, 0u, current_ip, &next_ip);
                    break;
                }
                ah = al / (uint8_t)imm;
                al = al % (uint8_t)imm;
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | al | ((uint16_t)ah << 8);
                xxemul_x86_set_szp_flags(emulator, al, 1u);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_BOUND: {
            uint8_t width = instruction->opcode[0].size;
            if (emulator->mode == XXEMUL_MODE_X86_64 || instruction->operand_count != 2u ||
                instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[1].type != CDISASM_OPERAND_MEMORY ||
                (width != 2u && width != 4u) || instruction->opcode[1].size != 2u * width) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &left, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[1], next_ip, &right, &page_fault_error);
            }
            if (status != XXEMUL_STATUS_OK) {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            int64_t index = (int64_t)xxemul_sign_extend(left, width);
            int64_t lower = (int64_t)xxemul_sign_extend(right & xxemul_mask_for_size(width), width);
            int64_t upper = (int64_t)xxemul_sign_extend(right >> (width * 8u), width);
            if (index < lower || index > upper) {
                if (emulator->windows) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc000008c));
                if (!emulator->dos_mode) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = xxemul_x86_dos_fault_interrupt(emulator, 5u, current_ip, &next_ip);
            }
            break;
        }
        case CDISASM_X86_NAME_INTO:
            /* #OF is a trap: save the following IP, with no error word.
             * Real-mode clients may install their own IVT4 handler. The
             * frame helper also clears TF, preventing an extra #DB here.
             * Keep the existing unhooked BIOS and protected-mode paths. */
            if (emulator->windows) {
                if (emulator->mode == XXEMUL_MODE_X86_64) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc000001d));
                status = XXEMUL_STATUS_OK;
                if (emulator->x86.flags & XXEMUL_X86_FLAG_OF) {
                    emulator->x86.ip = next_ip;
                    return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000095));
                }
                break;
            }
#if XXEMUL_ENABLE_MSDOS
            if (!emulator->dos_mode) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if ((emulator->x86.flags & XXEMUL_X86_FLAG_OF) != 0u) {
                uint64_t offset = 0u, segment = 0u;
                if ((emulator->dos_cr0 & 1u) == 0u) {
                    status = xxemul_load_integer(emulator, 4u * 4u, 2u, &offset);
                    if (status != XXEMUL_STATUS_OK) break;
                    status = xxemul_load_integer(emulator, 4u * 4u + 2u, 2u, &segment);
                    if (status != XXEMUL_STATUS_OK) break;
                }
                status = (offset != 0u || segment != 0u) ? xxemul_x86_dos_fault_interrupt(emulator, 4u, next_ip, &next_ip) : xxemul_bios_interrupt(emulator, 4u);
            } else {
                status = XXEMUL_STATUS_OK;
            }
            break;
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        case CDISASM_X86_NAME_RDTSC:
            if ((instruction->opcode_flags & CDISASM_PREFIX_LOCK) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* RDTSC always writes the full EDX:EAX pair, independently of
             * operand size. 32-bit writes clear their upper register halves.
             * This virtual CPU counts completed native steps, not host cycles. */
            emulator->x86.gpr[XXEMUL_X86_RAX] = (uint32_t)emulator->x86_tsc;
            emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(emulator->x86_tsc >> 32);
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_SYSENTER:
            /* No kernel ring to enter: continue at the next instruction so an
             * anti-debug probe or junk opcode does not abort the stub. */
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_RDTSCP:
            /* RDTSCP = RDTSC + TSC_AUX in ECX (0 when no auxiliary TSC). */
            emulator->x86.gpr[XXEMUL_X86_RAX] = (uint32_t)emulator->x86_tsc;
            emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(emulator->x86_tsc >> 32);
            emulator->x86.gpr[XXEMUL_X86_RCX] = 0u;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_CPUID: {
            uint32_t leaf = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            uint32_t subleaf = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RCX];
            uint32_t eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
            if (getenv("XXEMUL_TRACE_CPUID") != NULL) fprintf(stderr, "[xxemul cpuid] leaf=%x sub=%x\n", (unsigned)leaf, (unsigned)subleaf);
            if (leaf == 0u) {
                eax = UINT32_C(0x00000007);
                ebx = UINT32_C(0x756e6547); /* Genu */
                edx = UINT32_C(0x49656e69); /* ineI */
                ecx = UINT32_C(0x6c65746e); /* ntel */
            } else if (leaf == 1u) {
                /* Single-core Penryn-class profile: protectors reject CPUs
                 * without SSE/SSE2/CMOV/PAT, which VMProtect 3.8.x treats as an
                 * unsupported system (Initialization error 3). */
                eax = UINT32_C(0x0001067a); /* family 6, model 0x17, stepping 0xa */
                ebx = UINT32_C(0x00100800);
                ecx = UINT32_C(0x00000201); /* SSE3, SSSE3 */
                edx = UINT32_C(0x078bfbff); /* FPU TSC MSR PAE CX8 APIC SEP MTRR PGE MCA CMOV PAT PSE36 CLFSH MMX FXSR SSE SSE2 */
            } else if (leaf == 2u) {
                /* Cache/TLB descriptors of the same Penryn (32K L1I/L1D, 6M L2).
                 * AL is architecturally 1: it is the number of times the leaf
                 * must be queried, and druntime's core.cpuid counts it down to
                 * zero, so AL=0 made it query the leaf 2^32 times. */
                eax = UINT32_C(0x05b0b101);
                ebx = UINT32_C(0x005657f0);
                edx = UINT32_C(0x2cb4304e);
            } else if (leaf == UINT32_C(0x00000007)) {
                /* Structured extended features: nothing advertised. */
            } else if (leaf == UINT32_C(0x80000000)) {
                eax = UINT32_C(0x80000008);
            } else if (leaf == UINT32_C(0x80000001)) {
                /* No 64-bit long mode in the emulated 32-bit system profile. */
            } else if (leaf >= UINT32_C(0x80000002) && leaf <= UINT32_C(0x80000004)) {
                static const char brand[48] = "Genuine Intel(R) CPU 0000 @ 2.00GHz     ";
                size_t offset = (size_t)(leaf - UINT32_C(0x80000002)) * 16u;
                eax = (uint32_t)(uint8_t)brand[offset] | ((uint32_t)(uint8_t)brand[offset + 1u] << 8u) |
                      ((uint32_t)(uint8_t)brand[offset + 2u] << 16u) | ((uint32_t)(uint8_t)brand[offset + 3u] << 24u);
                ebx = (uint32_t)(uint8_t)brand[offset + 4u] | ((uint32_t)(uint8_t)brand[offset + 5u] << 8u) |
                      ((uint32_t)(uint8_t)brand[offset + 6u] << 16u) | ((uint32_t)(uint8_t)brand[offset + 7u] << 24u);
                ecx = (uint32_t)(uint8_t)brand[offset + 8u] | ((uint32_t)(uint8_t)brand[offset + 9u] << 8u) |
                      ((uint32_t)(uint8_t)brand[offset + 10u] << 16u) | ((uint32_t)(uint8_t)brand[offset + 11u] << 24u);
                edx = (uint32_t)(uint8_t)brand[offset + 12u] | ((uint32_t)(uint8_t)brand[offset + 13u] << 8u) |
                      ((uint32_t)(uint8_t)brand[offset + 14u] << 16u) | ((uint32_t)(uint8_t)brand[offset + 15u] << 24u);
            } else if (leaf == UINT32_C(0x80000008)) {
                eax = UINT32_C(0x00003027); /* 39-bit phys, 48-bit virt */
            }
            status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_EAX, eax);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_EBX, ebx);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_ECX, ecx);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_EDX, edx);
        } break;
        case CDISASM_X86_NAME_MOVHPS:
        case CDISASM_X86_NAME_MOVLPS:
        case CDISASM_X86_NAME_MOVHPD:
        case CDISASM_X86_NAME_MOVLPD:
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                size_t half = instruction->name_id == CDISASM_X86_NAME_MOVHPS || instruction->name_id == CDISASM_X86_NAME_MOVHPD ? 8u : 0u;
                const cdisasm_x86_operand *destination = &instruction->opcode[0];
                const cdisasm_x86_operand *source = &instruction->opcode[1];
                if (destination->type == CDISASM_OPERAND_REGISTER && destination->reg >= CDISASM_X86_REG_XMM0 && destination->reg <= CDISASM_X86_REG_XMM15 &&
                    source->type == CDISASM_OPERAND_MEMORY && source->size == 8u) {
                    status = xxemul_x86_read_operand(emulator, instruction, source, next_ip, &right);
                    if (status == XXEMUL_STATUS_OK) memcpy(emulator->x86.xmm[destination->reg - CDISASM_X86_REG_XMM0] + half, &right, sizeof(right));
                } else if (destination->type == CDISASM_OPERAND_MEMORY && destination->size == 8u && source->type == CDISASM_OPERAND_REGISTER &&
                           source->reg >= CDISASM_X86_REG_XMM0 && source->reg <= CDISASM_X86_REG_XMM15) {
                    memcpy(&right, emulator->x86.xmm[source->reg - CDISASM_X86_REG_XMM0] + half, sizeof(right));
                    status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, right);
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
            }
            break;
        case CDISASM_X86_NAME_MOVHLPS:
        case CDISASM_X86_NAME_MOVLHPS:
        case CDISASM_X86_NAME_VMOVHLPS:
        case CDISASM_X86_NAME_VMOVLHPS:
            if (instruction->operand_count == 2u) {
                if (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 ||
                    instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 || instruction->opcode[1].type != CDISASM_OPERAND_REGISTER ||
                    instruction->opcode[1].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[1].reg > CDISASM_X86_REG_XMM15)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                uint8_t *dest = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                const uint8_t *src = emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0];
                if (instruction->name_id == CDISASM_X86_NAME_MOVHLPS) {
                    memcpy(dest, src + 8, 8);
                } else {
                    memcpy(dest + 8, src, 8);
                }
                status = XXEMUL_STATUS_OK;
            } else if (instruction->operand_count == 3u) {
                if (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 ||
                    instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 || instruction->opcode[1].type != CDISASM_OPERAND_REGISTER ||
                    instruction->opcode[1].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[1].reg > CDISASM_X86_REG_XMM15 ||
                    instruction->opcode[2].type != CDISASM_OPERAND_REGISTER || instruction->opcode[2].reg < CDISASM_X86_REG_XMM0 ||
                    instruction->opcode[2].reg > CDISASM_X86_REG_XMM15)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                uint8_t *dest = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                const uint8_t *s1 = emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0];
                const uint8_t *s2 = emulator->x86.xmm[instruction->opcode[2].reg - CDISASM_X86_REG_XMM0];
                uint8_t tmp[16];
                if (instruction->name_id == CDISASM_X86_NAME_VMOVHLPS) {
                    memcpy(tmp, s2 + 8, 8);
                    memcpy(tmp + 8, s1 + 8, 8);
                } else {
                    memcpy(tmp, s1, 8);
                    memcpy(tmp + 8, s2, 8);
                }
                memcpy(dest, tmp, 16);
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_BSF:
        case CDISASM_X86_NAME_BSR:
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].size == 0u ||
                instruction->opcode[0].size > 8u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            right &= xxemul_mask_for_size(instruction->opcode[0].size);
            if (right == 0u) {
                emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
                status = XXEMUL_STATUS_OK;
            } else {
                uint8_t bit;
                emulator->x86.flags &= ~XXEMUL_X86_FLAG_ZF;
                if (instruction->name_id == CDISASM_X86_NAME_BSF) {
                    for (bit = 0u; (right & (UINT64_C(1) << bit)) == 0u; ++bit) {
                    }
                } else {
                    for (bit = (uint8_t)(instruction->opcode[0].size * 8u - 1u); (right & (UINT64_C(1) << bit)) == 0u; --bit) {
                    }
                }
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, bit);
            }
            break;
        case CDISASM_X86_NAME_POPCNT:
        case CDISASM_X86_NAME_LZCNT:
        case CDISASM_X86_NAME_TZCNT:
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u) ||
                instruction->opcode[1].size != instruction->opcode[0].size)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            right &= xxemul_mask_for_size(size);
            target = 0u;
            if (instruction->name_id == CDISASM_X86_NAME_POPCNT) {
                uint64_t value = right;
                while (value != 0u) {
                    target += value & 1u;
                    value >>= 1u;
                }
            } else if (instruction->name_id == CDISASM_X86_NAME_LZCNT) {
                unsigned bit;
                unsigned bits = (unsigned)size * 8u;
                for (bit = 0u; bit < bits && (right & (UINT64_C(1) << (bits - bit - 1u))) == 0u; ++bit) {
                }
                target = bit;
            } else {
                unsigned bit;
                unsigned bits = (unsigned)size * 8u;
                for (bit = 0u; bit < bits && (right & (UINT64_C(1) << bit)) == 0u; ++bit) {
                }
                target = bit;
            }
            emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_ZF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_OF);
            if (instruction->name_id == CDISASM_X86_NAME_POPCNT) {
                if (right == 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
            } else {
                if (right == 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                if (target == 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
            }
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, target);
            break;
        case CDISASM_X86_NAME_MOVD:
        case CDISASM_X86_NAME_MOVQ:
        case CDISASM_X86_NAME_VMOVD:
        case CDISASM_X86_NAME_VMOVQ:
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                size_t op_size = (instruction->name_id == CDISASM_X86_NAME_MOVD || instruction->name_id == CDISASM_X86_NAME_VMOVD) ? 4u : 8u;
                if (instruction->opcode[0].size == 4u || instruction->opcode[0].size == 8u) {
                    if (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 ||
                        instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                        op_size = (size_t)instruction->opcode[0].size;
                }
                if (instruction->opcode[1].size == 4u || instruction->opcode[1].size == 8u) {
                    if (instruction->opcode[1].type != CDISASM_OPERAND_REGISTER || instruction->opcode[1].reg < CDISASM_X86_REG_XMM0 ||
                        instruction->opcode[1].reg > CDISASM_X86_REG_XMM15)
                        op_size = (size_t)instruction->opcode[1].size;
                }
                if (instruction->opcode[1].type == CDISASM_OPERAND_REGISTER && instruction->opcode[1].reg >= CDISASM_X86_REG_XMM0 &&
                    instruction->opcode[1].reg <= CDISASM_X86_REG_XMM15) {
                    right = 0;
                    memcpy(&right, emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0], op_size);
                    status = XXEMUL_STATUS_OK;
                } else if (instruction->opcode[1].size == op_size) {
                    status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
                if (status != XXEMUL_STATUS_OK) return status;
                if (instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[0].reg >= CDISASM_X86_REG_XMM0 &&
                    instruction->opcode[0].reg <= CDISASM_X86_REG_XMM15) {
                    uint8_t *destination = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                    memset(destination, 0, 16u);
                    memcpy(destination, &right, op_size);
                    status = XXEMUL_STATUS_OK;
                } else if (instruction->opcode[0].size == op_size) {
                    status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
            }
            break;
        case CDISASM_X86_NAME_MOVNTI:
            /* MOVNTI r/m32, r32 or r/m64, r64: identical data movement to a
             * normal store (no flags), with memory as the destination. */
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY ||
                (instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u) ||
                instruction->opcode[1].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[1].size != instruction->opcode[0].size)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status == XXEMUL_STATUS_OK)
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            break;
        case CDISASM_X86_NAME_MOVUPS:
        case CDISASM_X86_NAME_MOVAPS:
        case CDISASM_X86_NAME_MOVUPD:
        case CDISASM_X86_NAME_MOVAPD:
        case CDISASM_X86_NAME_MOVDQU:
        case CDISASM_X86_NAME_MOVDQA:
        case CDISASM_X86_NAME_VMOVUPS:
        case CDISASM_X86_NAME_VMOVAPS:
        case CDISASM_X86_NAME_VMOVUPD:
        case CDISASM_X86_NAME_VMOVAPD:
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t bytes[16];
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, bytes);
                if (status == XXEMUL_STATUS_OK) status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, bytes);
            }
            break;
        case CDISASM_X86_NAME_PXOR:
        case CDISASM_X86_NAME_VPXOR:
        case CDISASM_X86_NAME_XORPS:
        case CDISASM_X86_NAME_VXORPS:
        case CDISASM_X86_NAME_XORPD:
        case CDISASM_X86_NAME_VXORPD:
        case CDISASM_X86_NAME_POR:
        case CDISASM_X86_NAME_VPOR:
        case CDISASM_X86_NAME_ORPS:
        case CDISASM_X86_NAME_VORPS:
        case CDISASM_X86_NAME_ORPD:
        case CDISASM_X86_NAME_VORPD:
        case CDISASM_X86_NAME_PAND:
        case CDISASM_X86_NAME_VPAND:
        case CDISASM_X86_NAME_ANDPS:
        case CDISASM_X86_NAME_VANDPS:
        case CDISASM_X86_NAME_ANDPD:
        case CDISASM_X86_NAME_VANDPD:
        case CDISASM_X86_NAME_PANDN:
        case CDISASM_X86_NAME_VPANDN:
        case CDISASM_X86_NAME_ANDNPS:
        case CDISASM_X86_NAME_VANDNPS:
        case CDISASM_X86_NAME_ANDNPD:
        case CDISASM_X86_NAME_VANDNPD:
        case CDISASM_X86_NAME_PADDB:
        case CDISASM_X86_NAME_VPADDB:
        case CDISASM_X86_NAME_PADDW:
        case CDISASM_X86_NAME_VPADDW:
        case CDISASM_X86_NAME_PADDD:
        case CDISASM_X86_NAME_VPADDD:
        case CDISASM_X86_NAME_PADDQ:
        case CDISASM_X86_NAME_VPADDQ:
        case CDISASM_X86_NAME_PSUBB:
        case CDISASM_X86_NAME_VPSUBB:
        case CDISASM_X86_NAME_PSUBW:
        case CDISASM_X86_NAME_VPSUBW:
        case CDISASM_X86_NAME_PSUBD:
        case CDISASM_X86_NAME_VPSUBD:
        case CDISASM_X86_NAME_PSUBQ:
        case CDISASM_X86_NAME_VPSUBQ:
        case CDISASM_X86_NAME_PCMPEQB:
        case CDISASM_X86_NAME_VPCMPEQB:
        case CDISASM_X86_NAME_PCMPEQW:
        case CDISASM_X86_NAME_VPCMPEQW:
        case CDISASM_X86_NAME_PCMPEQD:
        case CDISASM_X86_NAME_VPCMPEQD:
        case CDISASM_X86_NAME_PCMPEQQ:
        case CDISASM_X86_NAME_VPCMPEQQ:
        case CDISASM_X86_NAME_PCMPGTB:
        case CDISASM_X86_NAME_VPCMPGTB:
        case CDISASM_X86_NAME_PCMPGTW:
        case CDISASM_X86_NAME_VPCMPGTW:
        case CDISASM_X86_NAME_PCMPGTD:
        case CDISASM_X86_NAME_VPCMPGTD:
        case CDISASM_X86_NAME_PCMPGTQ:
        case CDISASM_X86_NAME_VPCMPGTQ:
        case CDISASM_X86_NAME_PUNPCKLBW:
        case CDISASM_X86_NAME_VPUNPCKLBW:
        case CDISASM_X86_NAME_PUNPCKHBW:
        case CDISASM_X86_NAME_VPUNPCKHBW:
        case CDISASM_X86_NAME_PUNPCKLWD:
        case CDISASM_X86_NAME_VPUNPCKLWD:
        case CDISASM_X86_NAME_PUNPCKHWD:
        case CDISASM_X86_NAME_VPUNPCKHWD:
        case CDISASM_X86_NAME_PUNPCKLDQ:
        case CDISASM_X86_NAME_VPUNPCKLDQ:
        case CDISASM_X86_NAME_PUNPCKHDQ:
        case CDISASM_X86_NAME_VPUNPCKHDQ:
        case CDISASM_X86_NAME_PUNPCKLQDQ:
        case CDISASM_X86_NAME_VPUNPCKLQDQ:
        case CDISASM_X86_NAME_PUNPCKHQDQ:
        case CDISASM_X86_NAME_VPUNPCKHQDQ: status = xxemul_x86_simd_binary(emulator, instruction, next_ip); break;
        case CDISASM_X86_NAME_PACKUSWB: status = xxemul_x86_simd_binary(emulator, instruction, next_ip); break;
        case CDISASM_X86_NAME_PTEST:
        case CDISASM_X86_NAME_VPTEST: {
            uint8_t op1[16], op2[16];
            int zf = 1, cf = 1;
            size_t idx;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, op1);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, op2);
            if (status != XXEMUL_STATUS_OK) return status;
            for (idx = 0; idx < 16; ++idx) {
                if ((op1[idx] & op2[idx]) != 0) zf = 0;
                if (((~op1[idx]) & op2[idx]) != 0) cf = 0;
            }
            emulator->x86.flags &= ~(XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_ZF);
            if (zf) emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
            if (cf) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
        } break;
        case CDISASM_X86_NAME_PMOVMSKB:
        case CDISASM_X86_NAME_MOVMSKPS:
        case CDISASM_X86_NAME_MOVMSKPD:
        case CDISASM_X86_NAME_VMOVMSKPS:
        case CDISASM_X86_NAME_VMOVMSKPD:
            if (instruction->operand_count != 2u || instruction->opcode[1].type != CDISASM_OPERAND_REGISTER || instruction->opcode[1].reg < CDISASM_X86_REG_XMM0 ||
                instruction->opcode[1].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                const uint8_t *source = emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0];
                uint32_t mask = 0;
                size_t i;
                if (instruction->name_id == CDISASM_X86_NAME_PMOVMSKB) {
                    for (i = 0u; i < 16u; ++i) {
                        if (source[i] & 0x80u) mask |= (1u << i);
                    }
                } else if (instruction->name_id == CDISASM_X86_NAME_MOVMSKPS || instruction->name_id == CDISASM_X86_NAME_VMOVMSKPS) {
                    for (i = 0u; i < 4u; ++i) {
                        if (source[i * 4u + 3u] & 0x80u) mask |= (1u << i);
                    }
                } else {
                    for (i = 0u; i < 2u; ++i) {
                        if (source[i * 8u + 7u] & 0x80u) mask |= (1u << i);
                    }
                }
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, (uint64_t)mask);
            }
            break;
        case CDISASM_X86_NAME_PSHUFD:
        case CDISASM_X86_NAME_VPSHUFD:
        case CDISASM_X86_NAME_PSHUFHW:
        case CDISASM_X86_NAME_VPSHUFHW:
        case CDISASM_X86_NAME_PSHUFLW:
        case CDISASM_X86_NAME_VPSHUFLW:
            if (instruction->operand_count != 3u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t src[16];
                uint8_t dest[16];
                uint64_t imm_val = 0;
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, src);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &imm_val);
                if (status != XXEMUL_STATUS_OK) return status;
                uint8_t imm = (uint8_t)imm_val;

                if (instruction->name_id == CDISASM_X86_NAME_PSHUFD || instruction->name_id == CDISASM_X86_NAME_VPSHUFD) {
                    uint32_t s[4], d[4];
                    memcpy(s, src, 16u);
                    d[0] = s[(imm >> 0) & 3u];
                    d[1] = s[(imm >> 2) & 3u];
                    d[2] = s[(imm >> 4) & 3u];
                    d[3] = s[(imm >> 6) & 3u];
                    memcpy(dest, d, 16u);
                } else if (instruction->name_id == CDISASM_X86_NAME_PSHUFLW || instruction->name_id == CDISASM_X86_NAME_VPSHUFLW) {
                    uint16_t s[8], d[8];
                    memcpy(s, src, 16u);
                    d[0] = s[(imm >> 0) & 3u];
                    d[1] = s[(imm >> 2) & 3u];
                    d[2] = s[(imm >> 4) & 3u];
                    d[3] = s[(imm >> 6) & 3u];
                    d[4] = s[4];
                    d[5] = s[5];
                    d[6] = s[6];
                    d[7] = s[7];
                    memcpy(dest, d, 16u);
                } else {
                    uint16_t s[8], d[8];
                    memcpy(s, src, 16u);
                    d[0] = s[0];
                    d[1] = s[1];
                    d[2] = s[2];
                    d[3] = s[3];
                    d[4] = s[4u + ((imm >> 0) & 3u)];
                    d[5] = s[4u + ((imm >> 2) & 3u)];
                    d[6] = s[4u + ((imm >> 4) & 3u)];
                    d[7] = s[4u + ((imm >> 6) & 3u)];
                    memcpy(dest, d, 16u);
                }
                status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, dest);
            }
            break;
        case CDISASM_X86_NAME_SHUFPS:
        case CDISASM_X86_NAME_SHUFPD:
            if (instruction->operand_count != 3u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t d_orig[16];
                uint8_t src[16];
                uint8_t dest[16];
                uint64_t imm_val = 0;
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, d_orig);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, src);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &imm_val);
                if (status != XXEMUL_STATUS_OK) return status;
                uint8_t imm = (uint8_t)imm_val;

                if (instruction->name_id == CDISASM_X86_NAME_SHUFPS) {
                    uint32_t d_in[4], s[4], d[4];
                    memcpy(d_in, d_orig, 16u);
                    memcpy(s, src, 16u);
                    d[0] = d_in[(imm >> 0) & 3u];
                    d[1] = d_in[(imm >> 2) & 3u];
                    d[2] = s[(imm >> 4) & 3u];
                    d[3] = s[(imm >> 6) & 3u];
                    memcpy(dest, d, 16u);
                } else {
                    uint64_t d_in[2], s[2], d[2];
                    memcpy(d_in, d_orig, 16u);
                    memcpy(s, src, 16u);
                    d[0] = d_in[(imm >> 0) & 1u];
                    d[1] = s[(imm >> 1) & 1u];
                    memcpy(dest, d, 16u);
                }
                status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, dest);
            }
            break;
        case CDISASM_X86_NAME_PSLLW:
        case CDISASM_X86_NAME_PSLLD:
        case CDISASM_X86_NAME_PSLLQ:
        case CDISASM_X86_NAME_PSRLW:
        case CDISASM_X86_NAME_PSRLD:
        case CDISASM_X86_NAME_PSRLQ:
        case CDISASM_X86_NAME_PSRAW:
        case CDISASM_X86_NAME_PSRAD: {
            uint8_t source[16], result[16] = {0};
            const cdisasm_x86_operand *count = &instruction->opcode[1];
            unsigned lane_size = 2u;
            int shift_left = instruction->name_id == CDISASM_X86_NAME_PSLLW || instruction->name_id == CDISASM_X86_NAME_PSLLD ||
                             instruction->name_id == CDISASM_X86_NAME_PSLLQ;
            int arithmetic = instruction->name_id == CDISASM_X86_NAME_PSRAW || instruction->name_id == CDISASM_X86_NAME_PSRAD;
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, source);
            if (status != XXEMUL_STATUS_OK) break;
            if (count->type == CDISASM_OPERAND_IMMEDIATE) {
                right = count->imm;
            } else {
                uint8_t count_bytes[16];
                status = xxemul_x86_read_xmm_operand(emulator, instruction, count, next_ip, count_bytes);
                if (status != XXEMUL_STATUS_OK) break;
                right = 0u;
                for (unsigned i = 0u; i < 8u; ++i) right |= (uint64_t)count_bytes[i] << (8u * i);
            }
            if (instruction->name_id == CDISASM_X86_NAME_PSLLD || instruction->name_id == CDISASM_X86_NAME_PSRLD ||
                instruction->name_id == CDISASM_X86_NAME_PSRAD) lane_size = 4u;
            if (instruction->name_id == CDISASM_X86_NAME_PSLLQ || instruction->name_id == CDISASM_X86_NAME_PSRLQ) lane_size = 8u;
            if (right < lane_size * 8u || arithmetic) {
                for (unsigned i = 0u; i < 16u; i += lane_size) {
                    uint64_t lane = 0u;
                    unsigned bits = lane_size * 8u;
                    unsigned shift = (unsigned)(right < bits ? right : bits - 1u);
                    for (unsigned j = 0u; j < lane_size; ++j) lane |= (uint64_t)source[i + j] << (8u * j);
                    if (shift_left) lane <<= shift;
                    else {
                        if (arithmetic && (source[i + lane_size - 1u] & 0x80u)) lane |= UINT64_MAX << bits;
                        lane >>= shift;
                    }
                    for (unsigned j = 0u; j < lane_size; ++j) result[i + j] = (uint8_t)(lane >> (8u * j));
                }
            }
            status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
        } break;
        case CDISASM_X86_NAME_PSLLDQ:
        case CDISASM_X86_NAME_PSRLDQ: {
            uint8_t source[16], result[16] = {0};
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, source);
            if (status != XXEMUL_STATUS_OK) break;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) break;
            if (right < sizeof(result)) {
                size_t count = (size_t)right;
                if (instruction->name_id == CDISASM_X86_NAME_PSLLDQ) memcpy(result + count, source, sizeof(result) - count);
                else memcpy(result, source + count, sizeof(result) - count);
            }
            status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
        } break;
        case CDISASM_X86_NAME_AESKEYGENASSIST: {
            uint8_t source[16], result[16];
            unsigned pair, row;
            if (instruction->operand_count != 3u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
            if (status != XXEMUL_STATUS_OK) break;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) break;
            /* The odd source words produce SubWord and RotWord(SubWord) pairs. */
            for (pair = 0u; pair < 16u; pair += 8u) {
                for (row = 0u; row < 4u; ++row)
                    result[pair + row] = xxemul_x86_aes_sbox[source[pair + 4u + row]];
                for (row = 0u; row < 4u; ++row)
                    result[pair + 4u + row] = result[pair + ((row + 1u) & 3u)];
                result[pair + 4u] ^= (uint8_t)right;
            }
            status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
        } break;
        case CDISASM_X86_NAME_AESENC:
        case CDISASM_X86_NAME_AESENCLAST: {
            uint8_t state[16], key[16], result[16];
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, state);
            if (status != XXEMUL_STATUS_OK) break;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, key);
            if (status != XXEMUL_STATUS_OK) break;
            xxemul_x86_aes_round(state, key, instruction->name_id == CDISASM_X86_NAME_AESENCLAST, result);
            status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
        } break;
        case CDISASM_X86_NAME_PSHUFB:
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t d_orig[16];
                uint8_t mask[16];
                uint8_t dest[16];
                size_t i;
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, d_orig);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, mask);
                if (status != XXEMUL_STATUS_OK) return status;
                for (i = 0u; i < 16u; ++i) {
                    if (mask[i] & 0x80u) {
                        dest[i] = 0u;
                    } else {
                        dest[i] = d_orig[mask[i] & 0x0fu];
                    }
                }
                status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, dest);
            }
            break;
        case CDISASM_X86_NAME_CVTSI2SS:
        case CDISASM_X86_NAME_CVTSI2SD:
        case CDISASM_X86_NAME_VCVTSI2SS:
        case CDISASM_X86_NAME_VCVTSI2SD:
            /* SSE: CVTSI2SD xmm, r/m (2-op). VEX: VCVTSI2SD xmm, xmm_src1, r/m
             * (3-op) — the integer is the last operand and the dest's upper
             * bits come from src1. */
            {
                int is_vex = (instruction->operand_count == 3u);
                int single = instruction->name_id == CDISASM_X86_NAME_CVTSI2SS || instruction->name_id == CDISASM_X86_NAME_VCVTSI2SS;
                const cdisasm_x86_operand *int_op = is_vex ? &instruction->opcode[2] : &instruction->opcode[1];
                const cdisasm_x86_operand *src1_op = is_vex ? &instruction->opcode[1] : &instruction->opcode[0];
                uint8_t dest_bytes[16];
                int64_t integer;
                if ((is_vex ? instruction->operand_count != 3u : instruction->operand_count != 2u) ||
                    instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 ||
                    instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 || (int_op->size != 4u && int_op->size != 8u) ||
                    src1_op->type != CDISASM_OPERAND_REGISTER || src1_op->reg < CDISASM_X86_REG_XMM0 || src1_op->reg > CDISASM_X86_REG_XMM15)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = xxemul_x86_read_operand(emulator, instruction, int_op, next_ip, &right);
                if (status != XXEMUL_STATUS_OK) return status;
                memcpy(dest_bytes, emulator->x86.xmm[src1_op->reg - CDISASM_X86_REG_XMM0], 16u);
                integer = (int64_t)xxemul_sign_extend(right, int_op->size);
                if (single) {
                    float scalar = (float)integer;
                    memcpy(dest_bytes, &scalar, sizeof(scalar));
                } else {
                    double scalar = (double)integer;
                    memcpy(dest_bytes, &scalar, sizeof(scalar));
                }
                memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], dest_bytes, 16u);
            }
            break;
        case CDISASM_X86_NAME_CVTSS2SI:
        case CDISASM_X86_NAME_CVTTSS2SI:
        case CDISASM_X86_NAME_CVTSD2SI:
        case CDISASM_X86_NAME_CVTTSD2SI:
        case CDISASM_X86_NAME_VCVTSS2SI:
        case CDISASM_X86_NAME_VCVTTSS2SI:
        case CDISASM_X86_NAME_VCVTSD2SI:
        case CDISASM_X86_NAME_VCVTTSD2SI: {
            int single = instruction->name_id == CDISASM_X86_NAME_CVTSS2SI || instruction->name_id == CDISASM_X86_NAME_CVTTSS2SI ||
                         instruction->name_id == CDISASM_X86_NAME_VCVTSS2SI || instruction->name_id == CDISASM_X86_NAME_VCVTTSS2SI;
            int truncate = instruction->name_id == CDISASM_X86_NAME_CVTTSS2SI || instruction->name_id == CDISASM_X86_NAME_CVTTSD2SI ||
                           instruction->name_id == CDISASM_X86_NAME_VCVTTSS2SI || instruction->name_id == CDISASM_X86_NAME_VCVTTSD2SI;
            size_t source_size = single ? sizeof(float) : sizeof(double);
            uint64_t bits = 0u;
            double value;
            uint64_t result;
            if (instruction->operand_count != 2u || !xxemul_x86_is_gpr_operand(&instruction->opcode[0]))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_scalar(emulator, instruction, &instruction->opcode[1], next_ip, source_size, &bits);
            if (status != XXEMUL_STATUS_OK) return status;
            if (single) {
                float scalar;
                memcpy(&scalar, &bits, sizeof(scalar));
                value = (double)scalar;
            } else {
                memcpy(&value, &bits, sizeof(value));
            }
            result = xxemul_x86_sse_convert_to_integer(emulator, value, instruction->opcode[0].size, truncate);
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
            break;
        }
        case CDISASM_X86_NAME_CVTSS2SD:
        case CDISASM_X86_NAME_CVTSD2SS:
        case CDISASM_X86_NAME_VCVTSS2SD:
        case CDISASM_X86_NAME_VCVTSD2SS: {
            /* SSE 2-op (dest, src). VEX 3-op (dest, src1-merge, src2). */
            int to_double = instruction->name_id == CDISASM_X86_NAME_CVTSS2SD || instruction->name_id == CDISASM_X86_NAME_VCVTSS2SD;
            int is_vex = (instruction->operand_count == 3u);
            const cdisasm_x86_operand *src1_op = is_vex ? &instruction->opcode[1] : &instruction->opcode[0];
            const cdisasm_x86_operand *src2_op = is_vex ? &instruction->opcode[2] : &instruction->opcode[1];
            uint64_t bits = 0u;
            uint8_t dest_bytes[16];
            if ((is_vex ? instruction->operand_count != 3u : instruction->operand_count != 2u) || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 ||
                src1_op->type != CDISASM_OPERAND_REGISTER || src1_op->reg < CDISASM_X86_REG_XMM0 || src1_op->reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_scalar(emulator, instruction, src2_op, next_ip,
                                                to_double ? sizeof(float) : sizeof(double), &bits);
            if (status != XXEMUL_STATUS_OK) return status;
            memcpy(dest_bytes, emulator->x86.xmm[src1_op->reg - CDISASM_X86_REG_XMM0], 16u);
            if (to_double) {
                float scalar;
                double converted;
                memcpy(&scalar, &bits, sizeof(scalar));
                converted = (double)scalar;
                memcpy(dest_bytes, &converted, sizeof(converted));
            } else {
                double scalar;
                float converted;
                memcpy(&scalar, &bits, sizeof(scalar));
                converted = (float)scalar;
                memcpy(dest_bytes, &converted, sizeof(converted));
            }
            memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], dest_bytes, 16u);
            break;
        }
        case CDISASM_X86_NAME_CVTPS2PD:
        case CDISASM_X86_NAME_CVTDQ2PD: {
            uint64_t bits = 0u;
            uint8_t result[16];
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_scalar(emulator, instruction, &instruction->opcode[1], next_ip, 8u, &bits);
            if (status != XXEMUL_STATUS_OK) return status;
            if (instruction->name_id == CDISASM_X86_NAME_CVTPS2PD) {
                for (unsigned lane = 0u; lane < 2u; ++lane) {
                    uint32_t raw = (uint32_t)(bits >> (lane * 32u));
                    float scalar;
                    double converted;
                    memcpy(&scalar, &raw, sizeof(scalar));
                    converted = (double)scalar;
                    memcpy(result + lane * 8u, &converted, sizeof(converted));
                }
            } else {
                for (unsigned lane = 0u; lane < 2u; ++lane) {
                    int32_t raw = (int32_t)(uint32_t)(bits >> (lane * 32u));
                    double converted = (double)raw;
                    memcpy(result + lane * 8u, &converted, sizeof(converted));
                }
            }
            memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], result, 16u);
            break;
        }
        case CDISASM_X86_NAME_CVTPD2PS: {
            uint8_t source[16], result[16] = {0};
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
            if (status != XXEMUL_STATUS_OK) return status;
            for (unsigned lane = 0u; lane < 2u; ++lane) {
                double scalar;
                float converted;
                memcpy(&scalar, source + lane * 8u, sizeof(scalar));
                converted = (float)scalar;
                memcpy(result + lane * 4u, &converted, sizeof(converted));
            }
            memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], result, 16u);
            break;
        }
        case CDISASM_X86_NAME_CVTDQ2PS:
        case CDISASM_X86_NAME_CVTPS2DQ:
        case CDISASM_X86_NAME_CVTTPS2DQ: {
            uint8_t source[16], result[16];
            int to_int = instruction->name_id != CDISASM_X86_NAME_CVTDQ2PS;
            int truncate = instruction->name_id == CDISASM_X86_NAME_CVTTPS2DQ;
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
            if (status != XXEMUL_STATUS_OK) return status;
            for (unsigned lane = 0u; lane < 4u; ++lane) {
                if (to_int) {
                    float scalar;
                    memcpy(&scalar, source + lane * 4u, sizeof(scalar));
                    uint64_t converted = xxemul_x86_sse_convert_to_integer(emulator, (double)scalar, 4u, truncate);
                    uint32_t raw = (uint32_t)converted;
                    memcpy(result + lane * 4u, &raw, sizeof(raw));
                } else {
                    int32_t raw;
                    float converted;
                    memcpy(&raw, source + lane * 4u, sizeof(raw));
                    converted = (float)raw;
                    memcpy(result + lane * 4u, &converted, sizeof(converted));
                }
            }
            memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], result, 16u);
            break;
        }
        case CDISASM_X86_NAME_CVTPD2DQ:
        case CDISASM_X86_NAME_CVTTPD2DQ: {
            uint8_t source[16], result[16] = {0};
            int truncate = instruction->name_id == CDISASM_X86_NAME_CVTTPD2DQ;
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
            if (status != XXEMUL_STATUS_OK) return status;
            for (unsigned lane = 0u; lane < 2u; ++lane) {
                double scalar;
                memcpy(&scalar, source + lane * 8u, sizeof(scalar));
                uint64_t converted = xxemul_x86_sse_convert_to_integer(emulator, scalar, 4u, truncate);
                uint32_t raw = (uint32_t)converted;
                memcpy(result + lane * 4u, &raw, sizeof(raw));
            }
            memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], result, 16u);
            break;
        }
        case CDISASM_X86_NAME_MOVDDUP: {
            uint8_t result[16];
            const cdisasm_x86_operand *source = &instruction->opcode[1];
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (source->type == CDISASM_OPERAND_MEMORY && source->size == 8u) {
                status = xxemul_x86_read_operand(emulator, instruction, source, next_ip, &right);
                if (status != XXEMUL_STATUS_OK) break;
                memcpy(result, &right, 8u);
            } else {
                status = xxemul_x86_read_xmm_operand(emulator, instruction, source, next_ip, result);
                if (status != XXEMUL_STATUS_OK) break;
            }
            memcpy(result + 8u, result, 8u);
            status = xxemul_x86_write_xmm_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
        } break;
        case CDISASM_X86_NAME_VMOVSS:
        case CDISASM_X86_NAME_VMOVSD:
            /* VEX register-merge form: VMOVSD xmm1, xmm2, xmm3 -> dest = xmm2
             * with its low scalar replaced by xmm3's low scalar (rest of YMM
             * zeroed). The 2-operand load/store forms fall through to the
             * shared logic below. */
            if (instruction->operand_count == 3u) {
                size_t scalar_size = instruction->name_id == CDISASM_X86_NAME_VMOVSS ? sizeof(float) : sizeof(double);
                uint8_t dest_bytes[16];
                if (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 ||
                    instruction->opcode[1].type != CDISASM_OPERAND_REGISTER || instruction->opcode[1].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[1].reg > CDISASM_X86_REG_XMM15 ||
                    instruction->opcode[2].type != CDISASM_OPERAND_REGISTER || instruction->opcode[2].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[2].reg > CDISASM_X86_REG_XMM15)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                memcpy(dest_bytes, emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0], 16u);
                memcpy(dest_bytes, emulator->x86.xmm[instruction->opcode[2].reg - CDISASM_X86_REG_XMM0], scalar_size);
                memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], dest_bytes, 16u);
                status = XXEMUL_STATUS_OK;
                break;
            }
            /* fall through to the 2-operand MOVSS/MOVSD load/store logic */
        case CDISASM_X86_NAME_MOVSS:
        case CDISASM_X86_NAME_MOVSD:
            if (instruction->name_id == CDISASM_X86_NAME_MOVSD && instruction->operand_count == 2u && instruction->opcode[0].type == CDISASM_OPERAND_MEMORY &&
                instruction->opcode[1].type == CDISASM_OPERAND_MEMORY) {
                status = xxemul_x86_string(emulator, instruction, current_ip, &next_ip);
                break;
            }
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                size_t scalar_size = (instruction->name_id == CDISASM_X86_NAME_MOVSS || instruction->name_id == CDISASM_X86_NAME_VMOVSS) ? sizeof(float) : sizeof(double);
                const cdisasm_x86_operand *destination = &instruction->opcode[0];
                const cdisasm_x86_operand *source = &instruction->opcode[1];
                if (destination->type == CDISASM_OPERAND_REGISTER && destination->reg >= CDISASM_X86_REG_XMM0 && destination->reg <= CDISASM_X86_REG_XMM15) {
                    uint8_t *xmm_destination = emulator->x86.xmm[destination->reg - CDISASM_X86_REG_XMM0];
                    if (source->type == CDISASM_OPERAND_REGISTER && source->reg >= CDISASM_X86_REG_XMM0 && source->reg <= CDISASM_X86_REG_XMM15) {
                        memmove(xmm_destination, emulator->x86.xmm[source->reg - CDISASM_X86_REG_XMM0], scalar_size);
                        status = XXEMUL_STATUS_OK;
                    } else if (source->type == CDISASM_OPERAND_MEMORY && source->size == scalar_size) {
                        status = xxemul_x86_read_operand(emulator, instruction, source, next_ip, &right);
                        if (status == XXEMUL_STATUS_OK) {
                            memset(xmm_destination, 0, 16u);
                            memcpy(xmm_destination, &right, scalar_size);
                        }
                    } else {
                        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    }
                } else if (destination->type == CDISASM_OPERAND_MEMORY && destination->size == scalar_size && source->type == CDISASM_OPERAND_REGISTER &&
                           source->reg >= CDISASM_X86_REG_XMM0 && source->reg <= CDISASM_X86_REG_XMM15) {
                    right = 0u;
                    memcpy(&right, emulator->x86.xmm[source->reg - CDISASM_X86_REG_XMM0], scalar_size);
                    status = xxemul_x86_write_operand(emulator, instruction, destination, next_ip, right);
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
            }
            break;
        case CDISASM_X86_NAME_FFREE:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_ST0 ||
                instruction->opcode[0].reg > CDISASM_X86_REG_ST7 || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                unsigned physical = (emulator->x87_top + instruction->opcode[0].reg - CDISASM_X86_REG_ST0) & 7u;
                emulator->x87_tags |= (uint16_t)(3u << (physical * 2u));
            }
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FINCSTP:
            if (instruction->operand_count != 0u || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            emulator->x87_top = (uint8_t)((emulator->x87_top + 1u) & 7u);
            emulator->x87_status &= (uint16_t)~0x0200u;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FDECSTP:
            if (instruction->operand_count != 0u || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            emulator->x87_top = (uint8_t)((emulator->x87_top + 7u) & 7u);
            emulator->x87_status &= (uint16_t)~0x0200u;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FDISI:
        case CDISASM_X86_NAME_FNDISI:
        case CDISASM_X86_NAME_FDISI8087_NOP:
        case CDISASM_X86_NAME_FENI:
        case CDISASM_X86_NAME_FNENI:
        case CDISASM_X86_NAME_FENI8087_NOP:
            /* Legacy 8087 interrupt controls are NOPs on the modeled x87. */
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FNINIT:
        case CDISASM_X86_NAME_FINIT:
            xxemul_x86_reset_x87(emulator);
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FNCLEX:
        case CDISASM_X86_NAME_FCLEX:
            emulator->x87_status &= UINT16_C(0x7f00);
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_WAIT:
            /* Delivery of a pending #MF is outside the current core profile. */
            status = xxemul_x87_pending_exception(emulator) ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FSAVE:
        case CDISASM_X86_NAME_FNSAVE:
        case CDISASM_X86_NAME_FRSTOR:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t legacy[108];
                int restore = instruction->name_id == CDISASM_X86_NAME_FRSTOR;
                int operand16 = emulator->mode == XXEMUL_MODE_X86_16;
                size_t size;
                if (instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) operand16 = !operand16;
                size = operand16 ? 94u : 108u;
                if (instruction->name_id != CDISASM_X86_NAME_FNSAVE && (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &target);
                if (status != XXEMUL_STATUS_OK) break;
                page_fault_error = UINT32_MAX;
                if (restore) {
                    status = xxemul_x86_guest_memory_tracked(emulator, target, legacy, size, 0, &page_fault_error);
                    if (status == XXEMUL_STATUS_OK) status = xxemul_x87_legacy_restore(emulator, legacy, size);
                } else {
                    status = xxemul_x87_legacy_save(emulator, legacy, size);
                    if (status == XXEMUL_STATUS_OK) status = xxemul_x86_guest_memory_tracked(emulator, target, legacy, size, 1, &page_fault_error);
                    if (status == XXEMUL_STATUS_OK) xxemul_x86_reset_x87(emulator);
                }
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            }
            break;
        case CDISASM_X86_NAME_ADDPS:
        case CDISASM_X86_NAME_SUBPS:
        case CDISASM_X86_NAME_MULPS:
        case CDISASM_X86_NAME_DIVPS:
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t source[16];
                float lhs[4], rhs[4];
                size_t lane;
                uint8_t *destination = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
                if (status != XXEMUL_STATUS_OK) return status;
                if (xxemul_packed128_available()) {
                    xxemul_packed128_binary((unsigned)xxemul_x86_packed_operation(instruction->name_id), destination, source);
                    break;
                }
                memcpy(lhs, destination, sizeof(lhs));
                memcpy(rhs, source, sizeof(rhs));
                for (lane = 0u; lane < 4u; ++lane) {
                    if (instruction->name_id == CDISASM_X86_NAME_ADDPS) lhs[lane] += rhs[lane];
                    else if (instruction->name_id == CDISASM_X86_NAME_SUBPS) lhs[lane] -= rhs[lane];
                    else if (instruction->name_id == CDISASM_X86_NAME_MULPS) lhs[lane] *= rhs[lane];
                    else lhs[lane] /= rhs[lane];
                }
                memcpy(destination, lhs, sizeof(lhs));
            }
            break;
        case CDISASM_X86_NAME_ADDPD:
        case CDISASM_X86_NAME_SUBPD:
        case CDISASM_X86_NAME_MULPD:
        case CDISASM_X86_NAME_DIVPD:
        case CDISASM_X86_NAME_MAXPD:
        case CDISASM_X86_NAME_MINPD:
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t source[16];
                double lhs[2], rhs[2];
                size_t lane;
                uint8_t *destination = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
                if (status != XXEMUL_STATUS_OK) return status;
                if (xxemul_packed128_available()) {
                    xxemul_packed128_binary((unsigned)xxemul_x86_packed_operation(instruction->name_id), destination, source);
                    break;
                }
                memcpy(lhs, destination, sizeof(lhs));
                memcpy(rhs, source, sizeof(rhs));
                for (lane = 0u; lane < 2u; ++lane) {
                    if (instruction->name_id == CDISASM_X86_NAME_ADDPD) lhs[lane] += rhs[lane];
                    else if (instruction->name_id == CDISASM_X86_NAME_SUBPD) lhs[lane] -= rhs[lane];
                    else if (instruction->name_id == CDISASM_X86_NAME_MULPD) lhs[lane] *= rhs[lane];
                    else if (instruction->name_id == CDISASM_X86_NAME_DIVPD) lhs[lane] /= rhs[lane];
                    else if (instruction->name_id == CDISASM_X86_NAME_MAXPD) lhs[lane] = (lhs[lane] > rhs[lane]) ? lhs[lane] : rhs[lane];
                    else lhs[lane] = (lhs[lane] < rhs[lane]) ? lhs[lane] : rhs[lane]; /* MINPD */
                }
                memcpy(destination, lhs, sizeof(lhs));
            }
            break;
        case CDISASM_X86_NAME_MAXPS:
        case CDISASM_X86_NAME_MINPS:
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint8_t source[16];
                float lhs[4], rhs[4];
                size_t lane;
                uint8_t *destination = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                status = xxemul_x86_read_xmm_operand(emulator, instruction, &instruction->opcode[1], next_ip, source);
                if (status != XXEMUL_STATUS_OK) return status;
                if (xxemul_packed128_available()) {
                    xxemul_packed128_binary((unsigned)xxemul_x86_packed_operation(instruction->name_id), destination, source);
                    break;
                }
                memcpy(lhs, destination, sizeof(lhs));
                memcpy(rhs, source, sizeof(rhs));
                for (lane = 0u; lane < 4u; ++lane) {
                    if (instruction->name_id == CDISASM_X86_NAME_MAXPS) lhs[lane] = (lhs[lane] > rhs[lane]) ? lhs[lane] : rhs[lane];
                    else lhs[lane] = (lhs[lane] < rhs[lane]) ? lhs[lane] : rhs[lane]; /* MINPS */
                }
                memcpy(destination, lhs, sizeof(lhs));
            }
            break;
        case CDISASM_X86_NAME_ADDSS:
        case CDISASM_X86_NAME_SUBSS:
        case CDISASM_X86_NAME_MULSS:
        case CDISASM_X86_NAME_DIVSS:
        case CDISASM_X86_NAME_ADDSD:
        case CDISASM_X86_NAME_SUBSD:
        case CDISASM_X86_NAME_MULSD:
        case CDISASM_X86_NAME_DIVSD:
        case CDISASM_X86_NAME_MAXSS:
        case CDISASM_X86_NAME_MINSS:
        case CDISASM_X86_NAME_MAXSD:
        case CDISASM_X86_NAME_MINSD:
        case CDISASM_X86_NAME_VADDSS:
        case CDISASM_X86_NAME_VSUBSS:
        case CDISASM_X86_NAME_VMULSS:
        case CDISASM_X86_NAME_VDIVSS:
        case CDISASM_X86_NAME_VADDSD:
        case CDISASM_X86_NAME_VSUBSD:
        case CDISASM_X86_NAME_VMULSD:
        case CDISASM_X86_NAME_VDIVSD:
        case CDISASM_X86_NAME_VMAXSS:
        case CDISASM_X86_NAME_VMINSS:
        case CDISASM_X86_NAME_VMAXSD:
        case CDISASM_X86_NAME_VMINSD:
            /* SSE scalar arith is 2-operand (dest OP= src); the VEX forms are
             * 3-operand (dest = src1 OP src2) and zero the rest of the dest
             * YMM. We model 128-bit XMM: dest = src1 with its low scalar
             * replaced by the result, which matches for the 128-bit view. */
            {
                uint16_t nm = instruction->name_id;
                int is_vex = (instruction->operand_count == 3u);
                int single = nm == CDISASM_X86_NAME_ADDSS || nm == CDISASM_X86_NAME_SUBSS || nm == CDISASM_X86_NAME_MULSS ||
                             nm == CDISASM_X86_NAME_DIVSS || nm == CDISASM_X86_NAME_MAXSS || nm == CDISASM_X86_NAME_MINSS ||
                             nm == CDISASM_X86_NAME_VADDSS || nm == CDISASM_X86_NAME_VSUBSS || nm == CDISASM_X86_NAME_VMULSS ||
                             nm == CDISASM_X86_NAME_VDIVSS || nm == CDISASM_X86_NAME_VMAXSS || nm == CDISASM_X86_NAME_VMINSS;
                int is_add = nm == CDISASM_X86_NAME_ADDSS || nm == CDISASM_X86_NAME_ADDSD || nm == CDISASM_X86_NAME_VADDSS || nm == CDISASM_X86_NAME_VADDSD;
                int is_sub = nm == CDISASM_X86_NAME_SUBSS || nm == CDISASM_X86_NAME_SUBSD || nm == CDISASM_X86_NAME_VSUBSS || nm == CDISASM_X86_NAME_VSUBSD;
                int is_mul = nm == CDISASM_X86_NAME_MULSS || nm == CDISASM_X86_NAME_MULSD || nm == CDISASM_X86_NAME_VMULSS || nm == CDISASM_X86_NAME_VMULSD;
                int is_div = nm == CDISASM_X86_NAME_DIVSS || nm == CDISASM_X86_NAME_DIVSD || nm == CDISASM_X86_NAME_VDIVSS || nm == CDISASM_X86_NAME_VDIVSD;
                int is_max = nm == CDISASM_X86_NAME_MAXSS || nm == CDISASM_X86_NAME_MAXSD || nm == CDISASM_X86_NAME_VMAXSS || nm == CDISASM_X86_NAME_VMAXSD;
                size_t scalar_size = single ? sizeof(float) : sizeof(double);
                const cdisasm_x86_operand *src1_op = is_vex ? &instruction->opcode[1] : &instruction->opcode[0];
                const cdisasm_x86_operand *src2_op = is_vex ? &instruction->opcode[2] : &instruction->opcode[1];
                uint8_t dest_bytes[16];
                uint64_t source_bits = 0u;
                if ((is_vex && instruction->operand_count != 3u) || (!is_vex && instruction->operand_count != 2u) ||
                    instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 ||
                    instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 || src1_op->type != CDISASM_OPERAND_REGISTER ||
                    src1_op->reg < CDISASM_X86_REG_XMM0 || src1_op->reg > CDISASM_X86_REG_XMM15)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                /* dest starts as a copy of src1 (the merge source); for SSE src1 is the dest. */
                memcpy(dest_bytes, emulator->x86.xmm[src1_op->reg - CDISASM_X86_REG_XMM0], 16u);
                if (src2_op->type == CDISASM_OPERAND_REGISTER && src2_op->reg >= CDISASM_X86_REG_XMM0 && src2_op->reg <= CDISASM_X86_REG_XMM15) {
                    memcpy(&source_bits, emulator->x86.xmm[src2_op->reg - CDISASM_X86_REG_XMM0], scalar_size);
                } else if (src2_op->type == CDISASM_OPERAND_MEMORY && src2_op->size == scalar_size) {
                    status = xxemul_x86_read_operand(emulator, instruction, src2_op, next_ip, &source_bits);
                    if (status != XXEMUL_STATUS_OK) return status;
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
                xxemul_packed128_scalar(is_add ? XXEMUL_PACKED128_SCALAR_ADD : is_sub ? XXEMUL_PACKED128_SCALAR_SUB : is_mul ? XXEMUL_PACKED128_SCALAR_MUL
                                        : is_div ? XXEMUL_PACKED128_SCALAR_DIV : is_max ? XXEMUL_PACKED128_SCALAR_MAX : XXEMUL_PACKED128_SCALAR_MIN,
                                        single, dest_bytes, source_bits);
                memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], dest_bytes, 16u);
            }
            break;
        case CDISASM_X86_NAME_VFMADD132SS: case CDISASM_X86_NAME_VFMADD213SS: case CDISASM_X86_NAME_VFMADD231SS:
        case CDISASM_X86_NAME_VFMADD132SD: case CDISASM_X86_NAME_VFMADD213SD: case CDISASM_X86_NAME_VFMADD231SD:
        case CDISASM_X86_NAME_VFMSUB132SS: case CDISASM_X86_NAME_VFMSUB213SS: case CDISASM_X86_NAME_VFMSUB231SS:
        case CDISASM_X86_NAME_VFMSUB132SD: case CDISASM_X86_NAME_VFMSUB213SD: case CDISASM_X86_NAME_VFMSUB231SD:
        case CDISASM_X86_NAME_VFNMADD132SS: case CDISASM_X86_NAME_VFNMADD213SS: case CDISASM_X86_NAME_VFNMADD231SS:
        case CDISASM_X86_NAME_VFNMADD132SD: case CDISASM_X86_NAME_VFNMADD213SD: case CDISASM_X86_NAME_VFNMADD231SD:
        case CDISASM_X86_NAME_VFNMSUB132SS: case CDISASM_X86_NAME_VFNMSUB213SS: case CDISASM_X86_NAME_VFNMSUB231SS:
        case CDISASM_X86_NAME_VFNMSUB132SD: case CDISASM_X86_NAME_VFNMSUB213SD: case CDISASM_X86_NAME_VFNMSUB231SD: {
            /* FMA3 scalar: 3 XMM operands, dest is also a source. For
             * VFMADDxyz dst,o1,o2 the digits pick the multiply/add roles out of
             * {dst,o1,o2}: 132 -> dst*o2 + o1, 213 -> o1*dst + o2,
             * 231 -> o1*o2 + dst. fmsub negates the addend, fnmadd the product,
             * fnmsub both. fma()/fmaf() give the single-rounding result. */
            uint16_t nm = instruction->name_id;
            int single = nm == CDISASM_X86_NAME_VFMADD132SS || nm == CDISASM_X86_NAME_VFMADD213SS || nm == CDISASM_X86_NAME_VFMADD231SS ||
                         nm == CDISASM_X86_NAME_VFMSUB132SS || nm == CDISASM_X86_NAME_VFMSUB213SS || nm == CDISASM_X86_NAME_VFMSUB231SS ||
                         nm == CDISASM_X86_NAME_VFNMADD132SS || nm == CDISASM_X86_NAME_VFNMADD213SS || nm == CDISASM_X86_NAME_VFNMADD231SS ||
                         nm == CDISASM_X86_NAME_VFNMSUB132SS || nm == CDISASM_X86_NAME_VFNMSUB213SS || nm == CDISASM_X86_NAME_VFNMSUB231SS;
            int order132 = nm == CDISASM_X86_NAME_VFMADD132SS || nm == CDISASM_X86_NAME_VFMADD132SD || nm == CDISASM_X86_NAME_VFMSUB132SS || nm == CDISASM_X86_NAME_VFMSUB132SD ||
                           nm == CDISASM_X86_NAME_VFNMADD132SS || nm == CDISASM_X86_NAME_VFNMADD132SD || nm == CDISASM_X86_NAME_VFNMSUB132SS || nm == CDISASM_X86_NAME_VFNMSUB132SD;
            int order213 = nm == CDISASM_X86_NAME_VFMADD213SS || nm == CDISASM_X86_NAME_VFMADD213SD || nm == CDISASM_X86_NAME_VFMSUB213SS || nm == CDISASM_X86_NAME_VFMSUB213SD ||
                           nm == CDISASM_X86_NAME_VFNMADD213SS || nm == CDISASM_X86_NAME_VFNMADD213SD || nm == CDISASM_X86_NAME_VFNMSUB213SS || nm == CDISASM_X86_NAME_VFNMSUB213SD;
            int neg_product = nm == CDISASM_X86_NAME_VFNMADD132SS || nm == CDISASM_X86_NAME_VFNMADD213SS || nm == CDISASM_X86_NAME_VFNMADD231SS ||
                              nm == CDISASM_X86_NAME_VFNMADD132SD || nm == CDISASM_X86_NAME_VFNMADD213SD || nm == CDISASM_X86_NAME_VFNMADD231SD ||
                              nm == CDISASM_X86_NAME_VFNMSUB132SS || nm == CDISASM_X86_NAME_VFNMSUB213SS || nm == CDISASM_X86_NAME_VFNMSUB231SS ||
                              nm == CDISASM_X86_NAME_VFNMSUB132SD || nm == CDISASM_X86_NAME_VFNMSUB213SD || nm == CDISASM_X86_NAME_VFNMSUB231SD;
            int neg_addend = nm == CDISASM_X86_NAME_VFMSUB132SS || nm == CDISASM_X86_NAME_VFMSUB213SS || nm == CDISASM_X86_NAME_VFMSUB231SS ||
                             nm == CDISASM_X86_NAME_VFMSUB132SD || nm == CDISASM_X86_NAME_VFMSUB213SD || nm == CDISASM_X86_NAME_VFMSUB231SD ||
                             nm == CDISASM_X86_NAME_VFNMSUB132SS || nm == CDISASM_X86_NAME_VFNMSUB213SS || nm == CDISASM_X86_NAME_VFNMSUB231SS ||
                             nm == CDISASM_X86_NAME_VFNMSUB132SD || nm == CDISASM_X86_NAME_VFNMSUB213SD || nm == CDISASM_X86_NAME_VFNMSUB231SD;
            size_t scalar_size = single ? sizeof(float) : sizeof(double);
            uint8_t dest_bytes[16];
            uint64_t a_bits = 0u, o1_bits = 0u, o2_bits = 0u;
            if (instruction->operand_count != 3u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 ||
                instruction->opcode[1].type != CDISASM_OPERAND_REGISTER || instruction->opcode[1].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[1].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            memcpy(dest_bytes, emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], 16u);
            memcpy(&a_bits, dest_bytes, scalar_size);
            memcpy(&o1_bits, emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0], scalar_size);
            if (instruction->opcode[2].type == CDISASM_OPERAND_REGISTER && instruction->opcode[2].reg >= CDISASM_X86_REG_XMM0 && instruction->opcode[2].reg <= CDISASM_X86_REG_XMM15) {
                memcpy(&o2_bits, emulator->x86.xmm[instruction->opcode[2].reg - CDISASM_X86_REG_XMM0], scalar_size);
            } else if (instruction->opcode[2].type == CDISASM_OPERAND_MEMORY && instruction->opcode[2].size == scalar_size) {
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &o2_bits);
                if (status != XXEMUL_STATUS_OK) return status;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (single) {
                float a, o1, o2, m1, m2, add, r;
                memcpy(&a, &a_bits, 4u); memcpy(&o1, &o1_bits, 4u); memcpy(&o2, &o2_bits, 4u);
                if (order132) { m1 = a; m2 = o2; add = o1; }
                else if (order213) { m1 = o1; m2 = a; add = o2; }
                else { m1 = o1; m2 = o2; add = a; }
                if (neg_product) m1 = -m1;
                if (neg_addend) add = -add;
                r = fmaf(m1, m2, add);
                memcpy(dest_bytes, &r, 4u);
            } else {
                double a, o1, o2, m1, m2, add, r;
                memcpy(&a, &a_bits, 8u); memcpy(&o1, &o1_bits, 8u); memcpy(&o2, &o2_bits, 8u);
                if (order132) { m1 = a; m2 = o2; add = o1; }
                else if (order213) { m1 = o1; m2 = a; add = o2; }
                else { m1 = o1; m2 = o2; add = a; }
                if (neg_product) m1 = -m1;
                if (neg_addend) add = -add;
                r = fma(m1, m2, add);
                memcpy(dest_bytes, &r, 8u);
            }
            memcpy(emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0], dest_bytes, 16u);
            break;
        }
        case CDISASM_X86_NAME_UCOMISS:
        case CDISASM_X86_NAME_COMISS:
        case CDISASM_X86_NAME_UCOMISD:
        case CDISASM_X86_NAME_COMISD:
        case CDISASM_X86_NAME_VUCOMISS:
        case CDISASM_X86_NAME_VCOMISS:
        case CDISASM_X86_NAME_VUCOMISD:
        case CDISASM_X86_NAME_VCOMISD:
            if (instruction->operand_count != 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 ||
                instruction->opcode[0].reg > CDISASM_X86_REG_XMM15)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                int single = instruction->name_id == CDISASM_X86_NAME_UCOMISS || instruction->name_id == CDISASM_X86_NAME_COMISS ||
                             instruction->name_id == CDISASM_X86_NAME_VUCOMISS || instruction->name_id == CDISASM_X86_NAME_VCOMISS;
                size_t scalar_size = single ? sizeof(float) : sizeof(double);
                const uint8_t *lhs_bits = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                uint64_t rhs_bits = 0u;
                int unordered, less, equal;
                if (instruction->opcode[1].type == CDISASM_OPERAND_REGISTER && instruction->opcode[1].reg >= CDISASM_X86_REG_XMM0 &&
                    instruction->opcode[1].reg <= CDISASM_X86_REG_XMM15) {
                    memcpy(&rhs_bits, emulator->x86.xmm[instruction->opcode[1].reg - CDISASM_X86_REG_XMM0], scalar_size);
                } else if (instruction->opcode[1].type == CDISASM_OPERAND_MEMORY && instruction->opcode[1].size == scalar_size) {
                    status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &rhs_bits);
                    if (status != XXEMUL_STATUS_OK) return status;
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
                if (single) {
                    float lhs, rhs;
                    memcpy(&lhs, lhs_bits, sizeof(lhs));
                    memcpy(&rhs, &rhs_bits, sizeof(rhs));
                    unordered = lhs != lhs || rhs != rhs;
                    less = lhs < rhs;
                    equal = lhs == rhs;
                } else {
                    double lhs, rhs;
                    memcpy(&lhs, lhs_bits, sizeof(lhs));
                    memcpy(&rhs, &rhs_bits, sizeof(rhs));
                    unordered = lhs != lhs || rhs != rhs;
                    less = lhs < rhs;
                    equal = lhs == rhs;
                }
                emulator->x86.flags &= ~(XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_ZF);
                if (unordered) emulator->x86.flags |= XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_ZF;
                else if (less) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                else if (equal) emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
            }
            break;
        case CDISASM_X86_NAME_FUCOM:
        case CDISASM_X86_NAME_FUCOMP:
        case CDISASM_X86_NAME_FUCOMPP:
        case CDISASM_X86_NAME_FCOMPP:
            status = xxemul_x87_compare_stack(emulator, instruction);
            break;
        case CDISASM_X86_NAME_FCOMI:
        case CDISASM_X86_NAME_FCOMIP:
        case CDISASM_X86_NAME_FUCOMI:
        case CDISASM_X86_NAME_FUCOMIP:
            status = xxemul_x87_compare_flags(emulator, instruction);
            break;
        case CDISASM_X86_NAME_FCMOVB:
        case CDISASM_X86_NAME_FCMOVNB:
        case CDISASM_X86_NAME_FCMOVE:
        case CDISASM_X86_NAME_FCMOVNE:
        case CDISASM_X86_NAME_FCMOVBE:
        case CDISASM_X86_NAME_FCMOVNBE:
        case CDISASM_X86_NAME_FCMOVU:
        case CDISASM_X86_NAME_FCMOVNU:
            status = xxemul_x87_conditional_move(emulator, instruction);
            break;
        case CDISASM_X86_NAME_FCOM:
        case CDISASM_X86_NAME_FCOMP: {
            double st0 = emulator->x87_depth > 0u ? emulator->x87_stack[0] : 0.0;
            double cmp_val = 0.0;
            if (instruction->operand_count == 0u) {
                cmp_val = emulator->x87_depth > 1u ? emulator->x87_stack[1] : 0.0;
            } else {
                page_fault_error = UINT32_MAX;
                status = xxemul_x87_read(emulator, instruction, &instruction->opcode[0], next_ip, &cmp_val, &page_fault_error);
                if (status != XXEMUL_STATUS_OK) {
                    status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                    break;
                }
            }
            emulator->x87_status &= UINT16_C(0xb8ff);
            if (st0 != st0 || cmp_val != cmp_val) {
                emulator->x87_status |= 0x4500u;
                if (instruction->name_id == CDISASM_X86_NAME_FCOMP) emulator->x87_status |= 0x0001u;
            } else if (st0 < cmp_val) {
                emulator->x87_status |= 0x0100u;
            } else if (st0 == cmp_val) {
                emulator->x87_status |= 0x4000u;
            }
            if (instruction->name_id == CDISASM_X86_NAME_FCOMP) {
                status = xxemul_x87_pop(emulator);
            } else {
                status = XXEMUL_STATUS_OK;
            }
        } break;
        case CDISASM_X86_NAME_FNSTSW:
        case CDISASM_X86_NAME_FSTSW:
            if (instruction->operand_count != 1u || instruction->opcode[0].size != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, xxemul_x87_status_word(emulator));
            break;
        case CDISASM_X86_NAME_FXAM: {
            unsigned top = emulator->x87_top;
            const uint8_t *raw = emulator->x87_raw[top];
            uint64_t significand = xxemul_x87_raw_significand(raw);
            const uint64_t integer_bit = UINT64_C(1) << 63u;
            unsigned exponent = raw[8] | ((raw[9] & 0x7fu) << 8u);
            uint16_t conditions = (raw[9] & 0x80u) ? 0x0200u : 0u;

            if (instruction->operand_count || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (((emulator->x87_tags >> (top * 2u)) & 3u) == 3u) {
                conditions |= 0x4100u; /* Empty. */
            } else if (!exponent) {
                conditions |= significand ? 0x4400u : 0x4000u; /* Denormal or zero. */
            } else if (significand & integer_bit) {
                if (exponent != 0x7fffu) conditions |= 0x0400u; /* Normal. */
                else conditions |= significand == integer_bit ? 0x0500u : 0x0100u; /* Infinity or NaN. */
            }
            emulator->x87_status = (emulator->x87_status & UINT16_C(0xb8ff)) | conditions;
            status = XXEMUL_STATUS_OK;
            break;
        }
        case CDISASM_X86_NAME_FTST: {
            unsigned top = emulator->x87_top;
            const uint8_t *raw = emulator->x87_raw[top];
            uint64_t significand = xxemul_x87_raw_significand(raw);
            unsigned exponent = raw[8] | ((raw[9] & 0x7fu) << 8u);
            uint16_t conditions = (raw[9] & 0x80u) ? 0x0100u : 0u;
            uint16_t exceptions = 0u;

            if (instruction->operand_count || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (((emulator->x87_tags >> (top * 2u)) & 3u) == 3u) {
                exceptions = 0x0041u;
            } else if (exponent && (!(significand >> 63u) ||
                       (exponent == 0x7fffu && significand != (UINT64_C(1) << 63u)))) {
                exceptions = 1u;
            } else if (!exponent && !significand) {
                conditions = 0x4000u;
            } else if (!exponent && !(significand >> 63u)) {
                exceptions = 2u;
            }
            if (exceptions & 1u) conditions = 0x4500u;
            emulator->x87_status = (emulator->x87_status & UINT16_C(0xb8ff)) | conditions | exceptions;
            if (exceptions & (uint16_t)~emulator->x87_control & 0x003fu) emulator->x87_status |= 0x8080u;
            status = XXEMUL_STATUS_OK;
            break;
        }
        case CDISASM_X86_NAME_FNSTCW:
        case CDISASM_X86_NAME_FSTCW:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY || instruction->opcode[0].size != 2u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, emulator->x87_control, &page_fault_error);
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_FLDCW:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY || instruction->opcode[0].size != 2u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &right, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) emulator->x87_control = (uint16_t)right;
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_FNSTENV:
        case CDISASM_X86_NAME_FSTENV:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint64_t addr = 0;
                status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &addr);
                if (status != XXEMUL_STATUS_OK) break;
                if (instruction->opcode[0].size == 14u || emulator->mode == XXEMUL_MODE_X86_16) {
                    uint8_t env[14];
                    uint16_t sw = (emulator->x87_status & UINT16_C(0xc7ff)) | ((uint16_t)emulator->x87_top << 11u);
                    uint16_t tag = xxemul_x87_saved_tags(emulator);
                    uint16_t ip_off = (uint16_t)current_ip;
                    uint16_t cs_sel = (uint16_t)emulator->x86.segment[XXEMUL_X86_CS];
                    memcpy(&env[0], &emulator->x87_control, 2);
                    memcpy(&env[2], &sw, 2);
                    memcpy(&env[4], &tag, 2);
                    memcpy(&env[6], &ip_off, 2);
                    memcpy(&env[8], &cs_sel, 2);
                    memset(&env[10], 0, 4);
                    status = xxemul_write_memory(emulator, addr, env, sizeof(env));
                } else {
                    uint8_t env[28];
                    uint32_t cw = emulator->x87_control;
                    uint32_t sw = (emulator->x87_status & UINT16_C(0xc7ff)) | ((uint16_t)emulator->x87_top << 11u);
                    uint32_t tag = xxemul_x87_saved_tags(emulator);
                    uint32_t ip_off = (uint32_t)current_ip;
                    uint32_t cs_sel = (uint16_t)emulator->x86.segment[XXEMUL_X86_CS];
                    memset(env, 0, sizeof(env));
                    memcpy(&env[0], &cw, 4);
                    memcpy(&env[4], &sw, 4);
                    memcpy(&env[8], &tag, 4);
                    memcpy(&env[12], &ip_off, 4);
                    memcpy(&env[16], &cs_sel, 4);
                    status = xxemul_write_memory(emulator, addr, env, sizeof(env));
                }
                if (status == XXEMUL_STATUS_OK) emulator->x87_control |= 0x003fu;
            }
            break;
        case CDISASM_X86_NAME_FLDENV:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint64_t addr = 0;
                status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &addr);
                if (status != XXEMUL_STATUS_OK) break;
                if (instruction->opcode[0].size == 14u || emulator->mode == XXEMUL_MODE_X86_16) {
                    uint8_t env[14];
                    status = xxemul_read_memory(emulator, addr, env, sizeof(env));
                    if (status == XXEMUL_STATUS_OK) {
                        memcpy(&emulator->x87_control, &env[0], 2);
                        memcpy(&emulator->x87_status, &env[2], 2);
                        memcpy(&emulator->x87_tags, &env[4], 2);
                        emulator->x87_top = (emulator->x87_status >> 11u) & 7u;
                    }
                } else {
                    uint8_t env[28];
                    status = xxemul_read_memory(emulator, addr, env, sizeof(env));
                    if (status == XXEMUL_STATUS_OK) {
                        uint32_t cw, sw, tags;
                        memcpy(&cw, &env[0], 4);
                        memcpy(&sw, &env[4], 4);
                        memcpy(&tags, &env[8], 4);
                        emulator->x87_control = (uint16_t)cw;
                        emulator->x87_status = (uint16_t)sw;
                        emulator->x87_tags = (uint16_t)tags;
                        emulator->x87_top = (emulator->x87_status >> 11u) & 7u;
                    }
                }
            }
            break;
        case CDISASM_X86_NAME_LAHF:
            emulator->x86.gpr[XXEMUL_X86_RAX] =
                (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) |
                (((emulator->x86.flags & (XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_ZF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_CF)) | UINT64_C(2)) << 8u);
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_SAHF:
            xxemul_x86_sahf(emulator);
            status = XXEMUL_STATUS_OK;
            break;

        case CDISASM_X86_NAME_FXCH:
            /* FXCH is legal on an empty x87 stack: it swaps tags as well as
             * values. Protectors (Private EXE Protector) execute `d9 c9` with
             * an empty stack right at the entry and expect it to just swap.
             * A pending unmasked exception should raise #MF, but the core has
             * no #MF delivery; refusing the instruction aborts the stub. */
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_ST0 ||
                instruction->opcode[0].reg > CDISASM_X86_REG_ST7)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            xxemul_x87_exchange(emulator, (unsigned)(instruction->opcode[0].reg - CDISASM_X86_REG_ST0));
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FIADD:
        case CDISASM_X86_NAME_FIMUL:
        case CDISASM_X86_NAME_FISUB:
        case CDISASM_X86_NAME_FISUBR:
        case CDISASM_X86_NAME_FIDIV:
        case CDISASM_X86_NAME_FIDIVR:
        case CDISASM_X86_NAME_FICOM:
        case CDISASM_X86_NAME_FICOMP: {
            double st0, operand, value = 0.0;
            uint16_t exceptions = 0u;
            int compare = instruction->name_id == CDISASM_X86_NAME_FICOM || instruction->name_id == CDISASM_X86_NAME_FICOMP;
            int empty = emulator->x87_depth == 0u;
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &right, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            operand = instruction->opcode[0].size == 2u ? (double)(int16_t)right : (double)(int32_t)right;
            st0 = empty ? -NAN : emulator->x87_stack[0];
            if (empty) exceptions = 0x0041u; /* IE and stack fault. */
            if (compare) {
                if (isnan(st0)) exceptions |= 1u;
            } else switch (instruction->name_id) {
                    case CDISASM_X86_NAME_FIADD: value = st0 + operand; break;
                    case CDISASM_X86_NAME_FIMUL:
                        if (isinf(st0) && operand == 0.0) {
                            exceptions |= 1u;
                            value = -NAN;
                        } else value = st0 * operand;
                        break;
                    case CDISASM_X86_NAME_FISUB: value = st0 - operand; break;
                    case CDISASM_X86_NAME_FISUBR: value = operand - st0; break;
                    default: {
                        double numerator = instruction->name_id == CDISASM_X86_NAME_FIDIV ? st0 : operand;
                        double denominator = instruction->name_id == CDISASM_X86_NAME_FIDIV ? operand : st0;
                        if (denominator == 0.0 && numerator == 0.0) {
                            exceptions |= 1u;
                            value = -NAN;
                        } else if (denominator == 0.0 && isfinite(numerator) && numerator != 0.0) {
                            exceptions |= 4u;
                            value = copysign(INFINITY, signbit(numerator) != signbit(denominator) ? -1.0 : 1.0);
                        } else value = numerator / denominator;
                        break;
                    }
                }
            emulator->x87_status &= (uint16_t)~0x0200u; /* C1: no modeled upward rounding. */
            emulator->x87_status |= exceptions;
            if ((exceptions & (uint16_t)~emulator->x87_control & 0x003fu) != 0u) {
                emulator->x87_status |= 0x8080u; /* Pending unmasked exception; preserve ST(0)/TOP. */
                status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                break;
            }
            if (compare) {
                emulator->x87_status &= UINT16_C(0xb8ff);
                if (isnan(st0)) emulator->x87_status |= 0x4500u;
                else if (st0 < operand) emulator->x87_status |= 0x0100u;
                else if (st0 == operand) emulator->x87_status |= 0x4000u;
                status = instruction->name_id == CDISASM_X86_NAME_FICOMP ? xxemul_x87_pop(emulator) : XXEMUL_STATUS_OK;
            } else {
                if (empty) emulator->x87_depth = 1u;
                emulator->x87_stack[0] = value;
                emulator->x87_is_int[0] = 0u;
                status = XXEMUL_STATUS_OK;
            }
            break;
        }
        case CDISASM_X86_NAME_FADD:
        case CDISASM_X86_NAME_FADDP:
        case CDISASM_X86_NAME_FMUL:
        case CDISASM_X86_NAME_FMULP:
        case CDISASM_X86_NAME_FSUB:
        case CDISASM_X86_NAME_FSUBP:
        case CDISASM_X86_NAME_FSUBR:
        case CDISASM_X86_NAME_FSUBRP:
        case CDISASM_X86_NAME_FDIV:
        case CDISASM_X86_NAME_FDIVP:
        case CDISASM_X86_NAME_FDIVR:
        case CDISASM_X86_NAME_FDIVRP:
            if (instruction->operand_count == 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (emulator->x87_depth == 0u) emulator->x87_depth = 1u;
            {
                double operand_value;
                unsigned destination = 0u;
                const cdisasm_opcode *source = &instruction->opcode[0];
                if (instruction->operand_count == 2u) {
                    if (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[0].reg < CDISASM_X86_REG_ST0 ||
                        instruction->opcode[0].reg > CDISASM_X86_REG_ST7)
                        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    destination = (unsigned)(instruction->opcode[0].reg - CDISASM_X86_REG_ST0);
                    source = &instruction->opcode[1];
                }
                if (destination >= emulator->x87_depth) emulator->x87_depth = (uint8_t)(destination + 1u);
                page_fault_error = UINT32_MAX;
                status = xxemul_x87_read(emulator, instruction, source, next_ip, &operand_value, &page_fault_error);
                if (status != XXEMUL_STATUS_OK) {
                    status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                    break;
                }
                status = xxemul_x87_binary_numeric(emulator, instruction->name_id, destination, operand_value);
            }
            break;
        case CDISASM_X86_NAME_FLD:
            if (instruction->operand_count != 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (instruction->opcode[0].type == CDISASM_OPERAND_MEMORY && instruction->opcode[0].size == 10u) {
                page_fault_error = UINT32_MAX;
                status = xxemul_x87_transfer_extended(emulator, instruction, next_ip, &page_fault_error, 0);
                if (status != XXEMUL_STATUS_OK) status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            {
                double value;
                page_fault_error = UINT32_MAX;
                status = xxemul_x87_read(emulator, instruction, &instruction->opcode[0], next_ip, &value, &page_fault_error);
                if (status == XXEMUL_STATUS_OK) status = xxemul_x87_push(emulator, value);
                else status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            }
            break;
        case CDISASM_X86_NAME_FLD1:
        case CDISASM_X86_NAME_FLDZ:
        case CDISASM_X86_NAME_FLDPI:
        case CDISASM_X86_NAME_FLDL2E:
        case CDISASM_X86_NAME_FLDL2T:
        case CDISASM_X86_NAME_FLDLG2:
        case CDISASM_X86_NAME_FLDLN2:
            if (instruction->operand_count != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                double value;
                switch (instruction->name_id) {
                    case CDISASM_X86_NAME_FLD1: value = 1.0; break;
                    case CDISASM_X86_NAME_FLDZ: value = 0.0; break;
                    case CDISASM_X86_NAME_FLDPI: value = 3.14159265358979323846; break;
                    case CDISASM_X86_NAME_FLDL2E: value = 1.44269504088896340736; break;
                    case CDISASM_X86_NAME_FLDL2T: value = 3.32192809488736234787; break;
                    case CDISASM_X86_NAME_FLDLG2: value = 0.30102999566398119521; break;
                    default: value = 0.69314718055994530942; break;
                }
                status = xxemul_x87_push(emulator, value);
            }
            break;
        case CDISASM_X86_NAME_FCHS:
        case CDISASM_X86_NAME_FABS:
            /* Tolerate junk on an empty register file (packer sleds). */
            if (instruction->operand_count != 0u || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (((emulator->x87_tags >> (emulator->x87_top * 2u)) & 3u) != 3u) {
                if (instruction->name_id == CDISASM_X86_NAME_FCHS) emulator->x87_raw[emulator->x87_top][9] ^= 0x80u;
                else emulator->x87_raw[emulator->x87_top][9] &= 0x7fu;
            }
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FYL2X: {
            double value = -NAN;
            uint16_t exceptions = 0u;

            if (instruction->operand_count != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (emulator->x87_depth < 2u) {
                exceptions = 0x0041u; /* IE and stack fault. */
            } else {
                double x = emulator->x87_stack[0];
                double y = emulator->x87_stack[1];

                if (isnan(x) || isnan(y)) {
                    value = isnan(x) ? x : y;
                } else if (x < 0.0 || (x == 0.0 && y == 0.0) ||
                           (isinf(x) && y == 0.0) || (x == 1.0 && isinf(y))) {
                    exceptions = 1u;
                } else if (x == 0.0) {
                    if (isfinite(y)) exceptions = 4u;
                    value = copysign(INFINITY, -y);
                } else {
                    value = y * log2(x);
                }
            }
            emulator->x87_status &= (uint16_t)~0x0200u; /* C1: no modeled upward rounding. */
            emulator->x87_status |= exceptions;
            if (exceptions & (uint16_t)~emulator->x87_control & 0x003fu) {
                emulator->x87_status |= 0x8080u;
                status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                break;
            }
            if (emulator->x87_depth < 2u) emulator->x87_depth = 2u;
            emulator->x87_stack[1] = value;
            emulator->x87_is_int[1] = 0u;
            status = xxemul_x87_pop(emulator);
            break;
        }
        case CDISASM_X86_NAME_FRNDINT:
            /* Tolerate junk on an empty register file (packer sleds). */
            if (instruction->operand_count != 0u ||
                (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            emulator->x87_status &= (uint16_t)~0x0200u;
            if (emulator->x87_depth > 0u && !emulator->x87_is_int[0] && isfinite(emulator->x87_stack[0])) {
                double value = emulator->x87_stack[0];
                double rounded = xxemul_x87_round_integral(value, emulator->x87_control);
                if (rounded != value) {
                    emulator->x87_status |= 0x0020u; /* PE */
                    if (fabs(rounded) > fabs(value)) emulator->x87_status |= 0x0200u;
                    emulator->x87_stack[0] = rounded;
                }
                xxemul_x87_result(emulator, 0u);
            }
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_FPREM:
        case CDISASM_X86_NAME_FPREM1:
        case CDISASM_X86_NAME_F2XM1:
        case CDISASM_X86_NAME_FPTAN:
        case CDISASM_X86_NAME_FPATAN:
        case CDISASM_X86_NAME_FXTRACT:
        case CDISASM_X86_NAME_FYL2XP1:
        case CDISASM_X86_NAME_FSQRT:
        case CDISASM_X86_NAME_FSINCOS:
        case CDISASM_X86_NAME_FSCALE:
        case CDISASM_X86_NAME_FSIN:
        case CDISASM_X86_NAME_FCOS:
            /* Packer sleds interleave these on an empty register file (after
             * FNINIT): a missing operand is a no-op rather than an error. */
            if (instruction->operand_count != 0u || (emulator->x87_status & (uint16_t)~emulator->x87_control & 0x003fu))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            emulator->x87_status &= (uint16_t)~0x0200u;
            status = xxemul_x87_function(emulator, instruction->name_id);
            break;
        case CDISASM_X86_NAME_FBSTP:
            page_fault_error = UINT32_MAX;
            status = xxemul_x87_fbstp(emulator, instruction, next_ip, &page_fault_error);
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_FILD:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* Protectors (Obsidium 1.3.6) use FPU junk on a full stack. A real
             * x87 raises #MF; the core has no #MF delivery, so treat the
             * instruction as a no-op instead of aborting the stub. */
            if (emulator->x87_depth == 8u) { status = XXEMUL_STATUS_OK; break; }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x87_push_int(emulator, right, instruction->opcode[0].size);
            break;
        case CDISASM_X86_NAME_FST:
        case CDISASM_X86_NAME_FSTP:
            if (instruction->name_id == CDISASM_X86_NAME_FSTP && instruction->operand_count == 1u &&
                instruction->opcode[0].type == CDISASM_OPERAND_MEMORY && instruction->opcode[0].size == 10u) {
                page_fault_error = UINT32_MAX;
                status = xxemul_x87_transfer_extended(emulator, instruction, next_ip, &page_fault_error, 1);
                if (status != XXEMUL_STATUS_OK) status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            if (instruction->operand_count != 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[0].reg >= CDISASM_X86_REG_ST0 &&
                instruction->opcode[0].reg <= CDISASM_X86_REG_ST7) {
                size_t reg_index = (size_t)(instruction->opcode[0].reg - CDISASM_X86_REG_ST0);
                /* Register-form FST/FSTP used as sled junk: an empty stack is a no-op. */
                if (emulator->x87_depth == 0u) {
                    status = XXEMUL_STATUS_OK;
                    break;
                }
                if (reg_index >= emulator->x87_depth) emulator->x87_depth = reg_index + 1u;
                emulator->x87_stack[reg_index] = emulator->x87_stack[0];
                emulator->x87_int_val[reg_index] = emulator->x87_int_val[0];
                emulator->x87_is_int[reg_index] = emulator->x87_is_int[0];
                if (instruction->name_id == CDISASM_X86_NAME_FSTP) status = xxemul_x87_pop(emulator);
                else status = XXEMUL_STATUS_OK;
                break;
            }
            if (instruction->opcode[0].type != CDISASM_OPERAND_MEMORY || (instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            right = xxemul_x87_numeric_store_bits(emulator, instruction->opcode[0].size);
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, right, &page_fault_error);
            if (status == XXEMUL_STATUS_OK && instruction->name_id == CDISASM_X86_NAME_FSTP) status = xxemul_x87_pop(emulator);
            else if (status != XXEMUL_STATUS_OK) status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_FIST:
        case CDISASM_X86_NAME_FISTP:
        case CDISASM_X86_NAME_FISTTP:
            if (instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* Same junk-op policy: empty stack is a no-op, not a fatal
             * unsupported instruction (Private EXE Protector, Obsidium). */
            if (emulator->x87_depth == 0u) { status = XXEMUL_STATUS_OK; break; }
            right = xxemul_x87_integer_result(emulator, instruction->opcode[0].size, instruction->name_id == CDISASM_X86_NAME_FISTTP);
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, right, &page_fault_error);
            if (status == XXEMUL_STATUS_OK && instruction->name_id != CDISASM_X86_NAME_FIST) status = xxemul_x87_pop(emulator);
            else if (status != XXEMUL_STATUS_OK) status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_NOP:
        case CDISASM_X86_NAME_FNOP:
        /* Later x87 units enter protected mode automatically. */
        case CDISASM_X86_NAME_FSETPM:
        case CDISASM_X86_NAME_FNSETPM:
        case CDISASM_X86_NAME_ENDBR32:
        case CDISASM_X86_NAME_ENDBR64:
        case CDISASM_X86_NAME_PAUSE:
        case CDISASM_X86_NAME_LFENCE:
        case CDISASM_X86_NAME_SFENCE:
        case CDISASM_X86_NAME_MFENCE:
        case CDISASM_X86_NAME_PREFETCH:
        case CDISASM_X86_NAME_PREFETCHW:
        case CDISASM_X86_NAME_PREFETCHNTA:
        case CDISASM_X86_NAME_PREFETCHT0:
        case CDISASM_X86_NAME_PREFETCHT1:
        case CDISASM_X86_NAME_PREFETCHT2:
        case CDISASM_X86_NAME_PREFETCHRST2:
        case CDISASM_X86_NAME_PREFETCHWT1:
        case CDISASM_X86_NAME_PREFETCHIT0:
        case CDISASM_X86_NAME_PREFETCHIT1:
        case CDISASM_X86_NAME_CLFLUSH:
        case CDISASM_X86_NAME_CLFLUSHOPT:
        case CDISASM_X86_NAME_CLWB: status = XXEMUL_STATUS_OK; break;
        case CDISASM_X86_NAME_XCHG:
            if (instruction->operand_count < 2u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!(instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[1].type == CDISASM_OPERAND_REGISTER &&
                  instruction->opcode[0].reg == instruction->opcode[1].reg)) {
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[1], next_ip, left);
            }
            break;
        case CDISASM_X86_NAME_CMPXCHG:
            if (instruction->operand_count < 2u || instruction->opcode[0].size == 0u || instruction->opcode[0].size > 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            target = emulator->x86.gpr[XXEMUL_X86_RAX] & xxemul_mask_for_size(size);
            xxemul_x86_set_sub_flags(emulator, target, left, target - left, size);
            if (target == left) {
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            } else {
                cdisasm_x86_reg_id accumulator = size == 1u   ? CDISASM_X86_REG_AL
                                                 : size == 2u ? CDISASM_X86_REG_AX
                                                 : size == 4u ? CDISASM_X86_REG_EAX
                                                              : CDISASM_X86_REG_RAX;
                status = xxemul_x86_write_register(emulator, accumulator, left);
            }
            break;
        case CDISASM_X86_NAME_CMPXCHG8B: {
            /* CMPXCHG8B m64: compare EDX:EAX with m64; if equal store ECX:EBX
             * and set ZF, else load m64 into EDX:EAX and clear ZF. A single
             * threaded emulator makes the LOCK form trivially atomic. Rust's
             * 32-bit std uses this for 64-bit atomics, so every rust x86 build
             * hit it during start-up. */
            uint64_t mem_value, compare_value, store_value;
            if (instruction->operand_count < 1u || instruction->opcode[0].size != 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &mem_value, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) { status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip); break; }
            compare_value = ((uint64_t)(uint32_t)emulator->x86.gpr[XXEMUL_X86_RDX] << 32) | (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            if (mem_value == compare_value) {
                store_value = ((uint64_t)(uint32_t)emulator->x86.gpr[XXEMUL_X86_RCX] << 32) | (uint32_t)emulator->x86.gpr[XXEMUL_X86_RBX];
                page_fault_error = UINT32_MAX;
                status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, store_value, &page_fault_error);
                if (status != XXEMUL_STATUS_OK) { status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip); break; }
                emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
            } else {
                status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_EAX, mem_value & UINT32_MAX);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_EDX, (mem_value >> 32) & UINT32_MAX);
                if (status != XXEMUL_STATUS_OK) return status;
                emulator->x86.flags &= ~XXEMUL_X86_FLAG_ZF;
            }
            break;
        }
        case CDISASM_X86_NAME_XADD:
            if (instruction->operand_count < 2u || instruction->opcode[0].size == 0u || instruction->opcode[0].size > 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &left, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            target = (left + right) & xxemul_mask_for_size(size);
            xxemul_x86_set_add_flags(emulator, left, right, target, size);
            /* The destination address is computed from the pre-instruction
             * register state.  Write it before replacing the source register;
             * the source may also be the destination's address register. */
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, target, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            if (status != XXEMUL_STATUS_OK) break;
            if (!(instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[1].type == CDISASM_OPERAND_REGISTER &&
                  instruction->opcode[0].reg == instruction->opcode[1].reg)) {
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[1], next_ip, left);
            }
            break;
        case CDISASM_X86_NAME_IMUL:
            if (instruction->operand_count == 1u) {
                int overflow;
                if (instruction->opcode[0].size != 1u && instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                size = instruction->opcode[0].size;
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
                if (status != XXEMUL_STATUS_OK) return status;
                left = emulator->x86.gpr[XXEMUL_X86_RAX] & xxemul_mask_for_size(size);
                right &= xxemul_mask_for_size(size);
                if (size == 8u) {
                    xxemul_x86_multiply_u64(left, right, &target, &saved_cf);
                    if ((int64_t)left < 0) saved_cf -= right;
                    if ((int64_t)right < 0) saved_cf -= left;
                    overflow = saved_cf != ((int64_t)target < 0 ? UINT64_MAX : 0u);
                } else {
                    int64_t product = (int64_t)xxemul_sign_extend(left, size) * (int64_t)xxemul_sign_extend(right, size);
                    uint64_t full = (uint64_t)product;
                    target = full & xxemul_mask_for_size(size);
                    saved_cf = (full >> (size * 8u)) & xxemul_mask_for_size(size);
                    overflow = product != (int64_t)xxemul_sign_extend(target, size);
                }
                if (size == 1u) {
                    status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_AX, target | (saved_cf << 8u));
                } else {
                    status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_AX : size == 4u ? CDISASM_X86_REG_EAX : CDISASM_X86_REG_RAX, target);
                    if (status == XXEMUL_STATUS_OK)
                        status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_DX : size == 4u ? CDISASM_X86_REG_EDX : CDISASM_X86_REG_RDX, saved_cf);
                }
                emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF);
                if (overflow) emulator->x86.flags |= XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
                break;
            }
            if (instruction->operand_count < 2u || instruction->operand_count > 3u || instruction->opcode[0].size < 2u || instruction->opcode[0].size > 8u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[instruction->operand_count == 2u ? 0u : 1u], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[instruction->operand_count == 2u ? 1u : 2u], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            {
                int overflow;
                uint64_t result;
                if (size < 8u) {
                    int64_t product = (int64_t)xxemul_sign_extend(left, size) * (int64_t)xxemul_sign_extend(right, size);
                    int64_t limit = INT64_C(1) << (size * 8u - 1u);
                    overflow = product < -limit || product >= limit;
                    result = (uint64_t)product & xxemul_mask_for_size(size);
                } else {
                    int64_t signed_left = (int64_t)left;
                    int64_t signed_right = (int64_t)right;
                    uint64_t abs_left = signed_left < 0 ? UINT64_C(0) - left : left;
                    uint64_t abs_right = signed_right < 0 ? UINT64_C(0) - right : right;
                    uint64_t limit = (signed_left < 0) != (signed_right < 0) ? UINT64_C(0x8000000000000000) : UINT64_C(0x7fffffffffffffff);
                    overflow = abs_left != 0u && abs_right > limit / abs_left;
                    result = left * right;
                }
                emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF);
                if (overflow) emulator->x86.flags |= XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
            }
            break;
        case CDISASM_X86_NAME_MUL:
            if (instruction->operand_count != 1u ||
                (instruction->opcode[0].size != 1u && instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            left = emulator->x86.gpr[XXEMUL_X86_RAX] & xxemul_mask_for_size(size);
            right &= xxemul_mask_for_size(size);
            if (size == 8u) {
                xxemul_x86_multiply_u64(left, right, &target, &saved_cf);
            } else {
                uint64_t product = left * right;
                target = product & xxemul_mask_for_size(size);
                saved_cf = product >> (size * 8u);
            }
            if (size == 1u) {
                status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_AX, target | (saved_cf << 8u));
            } else {
                status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_AX : size == 4u ? CDISASM_X86_REG_EAX : CDISASM_X86_REG_RAX, target);
                if (status == XXEMUL_STATUS_OK)
                    status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_DX : size == 4u ? CDISASM_X86_REG_EDX : CDISASM_X86_REG_RDX, saved_cf);
            }
            emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF);
            if (saved_cf != 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
            break;
        case CDISASM_X86_NAME_DIV:
        case CDISASM_X86_NAME_IDIV:
            if (instruction->operand_count != 1u ||
                (instruction->opcode[0].size != 1u && instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            if ((right & xxemul_mask_for_size(size)) == 0u) {
                if (emulator->dos_mode) {
                    status = xxemul_x86_dos_fault_interrupt(emulator, 0u, current_ip, &next_ip);
                    break;
                }
                return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000094));
            }
            if (size == 8u) {
                uint64_t low = emulator->x86.gpr[XXEMUL_X86_RAX];
                uint64_t high = emulator->x86.gpr[XXEMUL_X86_RDX];
                uint64_t quotient, remainder;
                if (!xxemul_x86_divide_wide(high, low, right, instruction->name_id == CDISASM_X86_NAME_IDIV, &quotient, &remainder)) {
                    if (emulator->dos_mode) {
                        status = xxemul_x86_dos_fault_interrupt(emulator, 0u, current_ip, &next_ip);
                        break;
                    }
                    return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000094));
                }
                status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_RAX, quotient);
                if (status == XXEMUL_STATUS_OK) status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_RDX, remainder);
                break;
            }
            {
                uint64_t quotient;
                uint64_t remainder;
                uint64_t dividend = size == 1u   ? emulator->x86.gpr[XXEMUL_X86_RAX] & UINT16_MAX
                                    : size == 2u ? ((emulator->x86.gpr[XXEMUL_X86_RDX] & UINT16_MAX) << 16u) | (emulator->x86.gpr[XXEMUL_X86_RAX] & UINT16_MAX)
                                                 : ((emulator->x86.gpr[XXEMUL_X86_RDX] & UINT32_MAX) << 32u) | (emulator->x86.gpr[XXEMUL_X86_RAX] & UINT32_MAX);
                if (instruction->name_id == CDISASM_X86_NAME_IDIV) {
                    int64_t signed_dividend = size == 1u   ? (int16_t)dividend
                                              : size == 2u ? (int32_t)dividend
                                                           : (int64_t)(int32_t)(dividend >> 32u) * INT64_C(4294967296) + (int64_t)(uint32_t)dividend;
                    int64_t divisor = (int64_t)xxemul_sign_extend(right, size);
                    int64_t signed_quotient;
                    int64_t limit = INT64_C(1) << (size * 8u - 1u);
                    if (signed_dividend == INT64_MIN && divisor == -1) {
                        if (emulator->dos_mode) {
                            status = xxemul_x86_dos_fault_interrupt(emulator, 0u, current_ip, &next_ip);
                            break;
                        }
                        return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000094));
                    }
                    signed_quotient = signed_dividend / divisor;
                    if (signed_quotient < -limit || signed_quotient >= limit) {
                        if (emulator->dos_mode) {
                            status = xxemul_x86_dos_fault_interrupt(emulator, 0u, current_ip, &next_ip);
                            break;
                        }
                        return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000094));
                    }
                    quotient = (uint64_t)signed_quotient & xxemul_mask_for_size(size);
                    remainder = (uint64_t)(signed_dividend % divisor) & xxemul_mask_for_size(size);
                } else {
                    uint64_t divisor = right & xxemul_mask_for_size(size);
                    quotient = dividend / divisor;
                    remainder = dividend % divisor;
                    if (quotient > xxemul_mask_for_size(size)) {
                        if (emulator->dos_mode) {
                            status = xxemul_x86_dos_fault_interrupt(emulator, 0u, current_ip, &next_ip);
                            break;
                        }
                        return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000094));
                    }
                }
                if (size == 1u) {
                    status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_AX, quotient | (remainder << 8u));
                } else {
                    status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_AX : CDISASM_X86_REG_EAX, quotient);
                    if (status == XXEMUL_STATUS_OK) status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_DX : CDISASM_X86_REG_EDX, remainder);
                }
            }
            break;
        case CDISASM_X86_NAME_BSWAP:
            if (instruction->operand_count < 1u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u)) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (instruction->opcode[0].size == 2u) {
                /* The 16-bit form has an architecturally undefined result.
                 * Model the observed AMD Ryzen behavior: clear the low word
                 * while preserving the upper register bits and flags. */
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, 0u);
                break;
            }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            right = 0u;
            for (size = 0u; size < instruction->opcode[0].size; ++size) {
                right = (right << 8u) | ((left >> (size * 8u)) & 0xffu);
            }
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            break;
        case CDISASM_X86_NAME_MOVBE:
            if (instruction->operand_count != 2u || instruction->opcode[0].size != instruction->opcode[1].size ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            right = 0u;
            while (size != 0u) {
                right = (right << 8u) | (left & 0xffu);
                left >>= 8u;
                --size;
            }
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            break;
        case CDISASM_X86_NAME_SHL:
        case CDISASM_X86_NAME_SHR:
        case CDISASM_X86_NAME_SAR:
        case CDISASM_X86_NAME_ROL:
        case CDISASM_X86_NAME_ROR:
        case CDISASM_X86_NAME_RCL:
        case CDISASM_X86_NAME_RCR: status = xxemul_x86_shift(emulator, instruction, next_ip); break;
        case CDISASM_X86_NAME_SHLD:
        case CDISASM_X86_NAME_SHRD:
            if (instruction->operand_count < 3u || instruction->opcode[0].size < 2u || instruction->opcode[0].size > 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &target);
            if (status != XXEMUL_STATUS_OK) return status;
            target &= size == 8u ? 63u : 31u;
            if (target == 0u) {
                if (emulator->mode == XXEMUL_MODE_X86_64 && instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && size == 4u) {
                    status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, left & UINT32_MAX);
                } else {
                    status = XXEMUL_STATUS_OK;
                }
                break;
            }
            if (target > (uint64_t)size * 8u) {
                if (size == 2u) {
                    /* Counts above the operand width are undefined. Model the
                     * observed AMD behavior by rotating the 16-bit source. */
                    unsigned extra = (unsigned)target - 16u;
                    uint64_t source = right & UINT64_C(0xffff);
                    int is_left = instruction->name_id == CDISASM_X86_NAME_SHLD;
                    uint64_t result = (is_left ? ((source << extra) | (source >> (16u - extra)))
                                               : ((source >> extra) | (source << (16u - extra)))) & UINT64_C(0xffff);
                    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF);
                    if ((source >> (is_left ? 16u - extra : extra - 1u)) & 1u) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                    xxemul_x86_set_szp_flags(emulator, result, size);
                    status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
                    break;
                }
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            {
                uint64_t bits = (uint64_t)size * 8u;
                uint64_t sign = UINT64_C(1) << (bits - 1u);
                uint64_t result;
                uint64_t carry;
                left &= xxemul_mask_for_size(size);
                right &= xxemul_mask_for_size(size);
                if (instruction->name_id == CDISASM_X86_NAME_SHLD) {
                    result = target == bits ? right : (left << target) | (right >> (bits - target));
                    carry = (left >> (bits - target)) & 1u;
                } else {
                    result = target == bits ? right : (left >> target) | (right << (bits - target));
                    carry = (left >> (target - 1u)) & 1u;
                }
                result &= xxemul_mask_for_size(size);
                emulator->x86.flags &= ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF);
                if (carry != 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                if (target == 1u && ((left ^ result) & sign) != 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_OF;
                xxemul_x86_set_szp_flags(emulator, result, size);
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, result);
            }
            break;
        case CDISASM_X86_NAME_SARX:
        case CDISASM_X86_NAME_SHLX:
        case CDISASM_X86_NAME_SHRX:
            if (instruction->operand_count != 3u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                (instruction->opcode[0].size != 4u && instruction->opcode[0].size != 8u) || instruction->opcode[1].size != instruction->opcode[0].size)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &target);
            if (status != XXEMUL_STATUS_OK) return status;
            {
                unsigned bits = (unsigned)size * 8u;
                unsigned count = (unsigned)target & (bits == 64u ? 63u : 31u);
                uint64_t mask = xxemul_mask_for_size(size);
                uint64_t sign = UINT64_C(1) << (bits - 1u);
                right &= mask;
                if (instruction->name_id == CDISASM_X86_NAME_SHLX) {
                    left = (right << count) & mask;
                } else if (instruction->name_id == CDISASM_X86_NAME_SHRX) {
                    left = right >> count;
                } else {
                    left = right >> count;
                    if (count != 0u && (right & sign) != 0u) left |= (~UINT64_C(0) << (bits - count)) & mask;
                }
            }
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, left);
            break;
        case CDISASM_X86_NAME_NEG:
        case CDISASM_X86_NAME_NOT:
            if (instruction->operand_count < 1u || instruction->opcode[0].size == 0u || instruction->opcode[0].size > 8u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            size = instruction->opcode[0].size;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) return status;
            right = instruction->name_id == CDISASM_X86_NAME_NEG ? (UINT64_C(0) - left) & xxemul_mask_for_size(size) : (~left) & xxemul_mask_for_size(size);
            if (instruction->name_id == CDISASM_X86_NAME_NEG) xxemul_x86_set_sub_flags(emulator, 0u, left, right, size);
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            break;
        case CDISASM_X86_NAME_BT:
        case CDISASM_X86_NAME_BTC:
        case CDISASM_X86_NAME_BTR:
        case CDISASM_X86_NAME_BTS:
            if (instruction->operand_count < 2u || (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER && instruction->opcode[0].type != CDISASM_OPERAND_MEMORY) ||
                instruction->opcode[0].size == 0u || instruction->opcode[0].size > 8u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            {
                uint64_t memory_address = 0u;
                uint8_t operand_size = instruction->opcode[0].size;
                uint8_t width = (uint8_t)(operand_size * 8u);
                if (instruction->opcode[0].type == CDISASM_OPERAND_MEMORY) {
                    status = xxemul_x86_effective_address(emulator, instruction, &instruction->opcode[0], next_ip, &memory_address);
                    if (status != XXEMUL_STATUS_OK) return status;
                    if (instruction->opcode[1].type == CDISASM_OPERAND_REGISTER) {
                        int64_t index = (int64_t)xxemul_sign_extend(right, instruction->opcode[1].size);
                        int64_t word = index / width;
                        if (index < 0 && index % width != 0) --word;
                        size = (uint8_t)(index - word * width);
                        memory_address += (uint64_t)(word * operand_size);
                        if (!(emulator->dos_mode || emulator->x86_segmented)) memory_address &= xxemul_x86_address_mask(emulator);
                    } else {
                        size = (uint8_t)(right & (width - 1u));
                    }
                    status = xxemul_x86_guest_load_integer(emulator, memory_address, operand_size, &left);
                } else {
                    size = (uint8_t)(right & (width - 1u));
                    status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
                }
                if (status != XXEMUL_STATUS_OK) return status;
                if ((left & (UINT64_C(1) << size)) != 0u) emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
                else emulator->x86.flags &= ~XXEMUL_X86_FLAG_CF;
                if (instruction->name_id == CDISASM_X86_NAME_BT) {
                    status = XXEMUL_STATUS_OK;
                } else {
                    if (instruction->name_id == CDISASM_X86_NAME_BTC) left ^= UINT64_C(1) << size;
                    else if (instruction->name_id == CDISASM_X86_NAME_BTR) left &= ~(UINT64_C(1) << size);
                    else left |= UINT64_C(1) << size;
                    status = instruction->opcode[0].type == CDISASM_OPERAND_MEMORY
                                 ? xxemul_x86_guest_store_integer(emulator, memory_address, operand_size, left)
                                 : xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, left);
                }
            }
            break;
        case CDISASM_X86_NAME_MOVSB:
        case CDISASM_X86_NAME_MOVSW:
        case CDISASM_X86_NAME_MOVSQ:
        case CDISASM_X86_NAME_STOSB:
        case CDISASM_X86_NAME_STOSW:
        case CDISASM_X86_NAME_STOSD:
        case CDISASM_X86_NAME_STOSQ:
        case CDISASM_X86_NAME_LODSB:
        case CDISASM_X86_NAME_LODSW:
        case CDISASM_X86_NAME_LODSD:
        case CDISASM_X86_NAME_LODSQ:
        case CDISASM_X86_NAME_CMPSB:
        case CDISASM_X86_NAME_CMPSW:
        case CDISASM_X86_NAME_CMPSQ:
        case CDISASM_X86_NAME_SCASB:
        case CDISASM_X86_NAME_SCASW:
        case CDISASM_X86_NAME_SCASD:
        case CDISASM_X86_NAME_SCASQ: status = xxemul_x86_string(emulator, instruction, current_ip, &next_ip); break;
        case CDISASM_X86_NAME_CMPSD:
            /* The mnemonic is shared: A7 is the string compare, F2 0F C2 /r ib
             * is the SSE2 scalar-double compare (xmm, xmm/m64, imm8). */
            if (!(instruction->operand_count == 3u && instruction->opcode[0].type == CDISASM_OPERAND_REGISTER &&
                  instruction->opcode[0].reg >= CDISASM_X86_REG_XMM0 && instruction->opcode[0].reg <= CDISASM_X86_REG_XMM15)) {
                status = xxemul_x86_string(emulator, instruction, current_ip, &next_ip);
                break;
            }
            /* fall through */
        case CDISASM_X86_NAME_CMPPS:
        case CDISASM_X86_NAME_CMPPD:
        case CDISASM_X86_NAME_CMPSS:
            /* CMPccPS/PD/SS/SD: each compared lane becomes an all-ones or
             * all-zero mask; the scalar forms keep the upper destination bits. */
            {
                uint16_t nm = instruction->name_id;
                int single = nm == CDISASM_X86_NAME_CMPPS || nm == CDISASM_X86_NAME_CMPSS;
                int scalar = nm == CDISASM_X86_NAME_CMPSS || nm == CDISASM_X86_NAME_CMPSD;
                size_t lane_size = single ? 4u : 8u;
                size_t source_size = scalar ? lane_size : 16u;
                size_t lanes = scalar ? 1u : 16u / lane_size;
                size_t lane;
                uint8_t source[16];
                uint8_t *destination;
                uint64_t imm_val = 0u;
                const cdisasm_x86_operand *src_op = &instruction->opcode[1];
                if (instruction->operand_count != 3u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER ||
                    instruction->opcode[0].reg < CDISASM_X86_REG_XMM0 || instruction->opcode[0].reg > CDISASM_X86_REG_XMM15 ||
                    instruction->opcode[2].type != CDISASM_OPERAND_IMMEDIATE)
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                memset(source, 0, sizeof(source));
                if (src_op->type == CDISASM_OPERAND_REGISTER && src_op->reg >= CDISASM_X86_REG_XMM0 && src_op->reg <= CDISASM_X86_REG_XMM15) {
                    memcpy(source, emulator->x86.xmm[src_op->reg - CDISASM_X86_REG_XMM0], 16u);
                } else if (src_op->type == CDISASM_OPERAND_MEMORY) {
                    uint64_t source_address;
                    status = xxemul_x86_effective_address(emulator, instruction, src_op, next_ip, &source_address);
                    if (status != XXEMUL_STATUS_OK) return status;
                    status = xxemul_x86_guest_memory(emulator, source_address, source, source_size, 0);
                    if (status != XXEMUL_STATUS_OK) return status;
                } else {
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[2], next_ip, &imm_val);
                if (status != XXEMUL_STATUS_OK) return status;
                destination = emulator->x86.xmm[instruction->opcode[0].reg - CDISASM_X86_REG_XMM0];
                for (lane = 0u; lane < lanes; ++lane) {
                    int unordered, less, equal, result;
                    if (single) {
                        float lhs, rhs;
                        memcpy(&lhs, destination + lane * 4u, sizeof(lhs));
                        memcpy(&rhs, source + lane * 4u, sizeof(rhs));
                        unordered = lhs != lhs || rhs != rhs;
                        less = lhs < rhs;
                        equal = lhs == rhs;
                    } else {
                        double lhs, rhs;
                        memcpy(&lhs, destination + lane * 8u, sizeof(lhs));
                        memcpy(&rhs, source + lane * 8u, sizeof(rhs));
                        unordered = lhs != lhs || rhs != rhs;
                        less = lhs < rhs;
                        equal = lhs == rhs;
                    }
                    switch ((unsigned)imm_val & 7u) {
                        case 0u: result = equal; break;                     /* EQ */
                        case 1u: result = less; break;                      /* LT */
                        case 2u: result = less || equal; break;             /* LE */
                        case 3u: result = unordered; break;                 /* UNORD */
                        case 4u: result = !equal; break;                    /* NEQ */
                        case 5u: result = !less; break;                     /* NLT */
                        case 6u: result = !(less || equal); break;          /* NLE */
                        default: result = !unordered; break;                /* ORD */
                    }
                    memset(destination + lane * lane_size, result ? 0xFF : 0x00, lane_size);
                }
                status = XXEMUL_STATUS_OK;
            }
            break;
        case CDISASM_X86_NAME_PUSHA:
        case CDISASM_X86_NAME_PUSHAD:
            if (emulator->mode == XXEMUL_MODE_X86_64) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            {
                static const uint8_t order[8] = {XXEMUL_X86_RAX, XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_RBX,
                                                 XXEMUL_X86_RSP, XXEMUL_X86_RBP, XXEMUL_X86_RSI, XXEMUL_X86_RDI};
                uint8_t op_size = (instruction->name_id == CDISASM_X86_NAME_PUSHA) ? 2u : 4u;
                uint64_t pusha_original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
                unsigned i;
                status = XXEMUL_STATUS_OK;
                for (i = 0u; i < 8u && status == XXEMUL_STATUS_OK; ++i) {
                    status = xxemul_x86_push_width(emulator, order[i] == XXEMUL_X86_RSP ? pusha_original_sp : emulator->x86.gpr[order[i]], op_size);
                }
                /* All or nothing: a faulting push must not leave SP moved. */
                if (status != XXEMUL_STATUS_OK) emulator->x86.gpr[XXEMUL_X86_RSP] = pusha_original_sp;
            }
            break;
        case CDISASM_X86_NAME_POPA:
        case CDISASM_X86_NAME_POPAD:
            if (emulator->mode == XXEMUL_MODE_X86_64) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            {
                static const uint8_t order[8] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RBP, XXEMUL_X86_RSP,
                                                 XXEMUL_X86_RBX, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_RAX};
                uint8_t op_size = (instruction->name_id == CDISASM_X86_NAME_POPA) ? 2u : 4u;
                uint64_t popped[8];
                unsigned i;
                /* All or nothing: read the whole frame before committing any
                 * register, and leave SP alone when a pop faults. */
                original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
                status = XXEMUL_STATUS_OK;
                for (i = 0u; i < 8u && status == XXEMUL_STATUS_OK; ++i) status = xxemul_x86_pop_width(emulator, &popped[i], op_size);
                if (status != XXEMUL_STATUS_OK) {
                    emulator->x86.gpr[XXEMUL_X86_RSP] = original_sp;
                    break;
                }
                for (i = 0u; i < 8u; ++i) {
                    if (order[i] == XXEMUL_X86_RSP) continue;
                    if (op_size == 2u) {
                        emulator->x86.gpr[order[i]] = (emulator->x86.gpr[order[i]] & ~UINT64_C(0xffff)) | (popped[i] & 0xffffu);
                    } else {
                        emulator->x86.gpr[order[i]] = (uint32_t)popped[i];
                    }
                }
            }
            break;
        case CDISASM_X86_NAME_CMC:
            emulator->x86.flags ^= XXEMUL_X86_FLAG_CF;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_CLC:
            emulator->x86.flags &= ~XXEMUL_X86_FLAG_CF;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_STC:
            emulator->x86.flags |= XXEMUL_X86_FLAG_CF;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_CLI:
            emulator->x86.flags &= ~XXEMUL_X86_FLAG_IF;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_STI:
            emulator->x86.flags |= XXEMUL_X86_FLAG_IF;
            if (emulator->dos_mode) emulator->dos_irq_shadow = 1u;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_CLD:
            emulator->x86.flags &= ~XXEMUL_X86_FLAG_DF;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_STD:
            emulator->x86.flags |= XXEMUL_X86_FLAG_DF;
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_ARPL:
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &left);
            if (status != XXEMUL_STATUS_OK) {
                break;
            }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) {
                break;
            }
            if ((left & 3u) < (right & 3u)) {
                left = (left & ~UINT64_C(3)) | (right & 3u);
                emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, left);
            } else {
                emulator->x86.flags &= ~XXEMUL_X86_FLAG_ZF;
                status = XXEMUL_STATUS_OK;
            }
            break;
        case CDISASM_X86_NAME_PUSHF:
        case CDISASM_X86_NAME_PUSHFD:
        case CDISASM_X86_NAME_PUSHFQ:
            size = instruction->name_id == CDISASM_X86_NAME_PUSHFD ? 4u : instruction->name_id == CDISASM_X86_NAME_PUSHFQ ? 8u : 2u;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_push_width_tracked(emulator, emulator->x86.flags, size, &page_fault_error);
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_POPF:
        case CDISASM_X86_NAME_POPFD:
        case CDISASM_X86_NAME_POPFQ:
            size = instruction->name_id == CDISASM_X86_NAME_POPFD ? 4u : instruction->name_id == CDISASM_X86_NAME_POPFQ ? 8u : 2u;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_pop_width_tracked(emulator, &right, size, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                if (emulator->dos_mode && !(emulator->dos_cr0 & 1u)) {
                    uint64_t mask = size == 2u ? UINT64_C(0x7fd5) : UINT64_C(0x247fd5);
                    /* Real-address 386+ POPF: reserved bits stay clear;
                     * 16-bit POPF preserves the upper EFLAGS half. RF clears. */
                    emulator->x86.flags = ((emulator->x86.flags & ~mask) | (right & mask) | UINT64_C(2)) & ~UINT64_C(0x18028);
                } else {
                    /* Only the operand-size part of the writable flags is
                     * replaced: a 16-bit POPF keeps EFLAGS bits 16+, VM/VIF/VIP
                     * are never loaded, reserved bits stay clear and a 32/64-bit
                     * POPF clears RF. Outside ring 0 IOPL is kept, and IF too
                     * when CPL > IOPL. Windows and Linux guests run in ring 3. */
                    uint64_t mask = size == 2u ? UINT64_C(0x7fd5) : UINT64_C(0x247fd5);
                    unsigned cpl = emulator->dos_mode                                               ? (unsigned)(emulator->x86.segment[XXEMUL_X86_CS] & 3u)
                                   : (emulator->windows != NULL || emulator->linux_process != NULL) ? 3u
                                                                                                    : 0u;
                    if (cpl != 0u) mask &= ~UINT64_C(0x3000);
                    if (cpl > ((emulator->x86.flags >> 12u) & 3u)) mask &= ~XXEMUL_X86_FLAG_IF;
                    emulator->x86.flags = ((emulator->x86.flags & ~mask) | (right & mask) | UINT64_C(2)) & UINT64_C(0x3f7fd7);
                    if (size != 2u) emulator->x86.flags &= ~XXEMUL_X86_FLAG_RF;
                }
            } else {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            }
            break;
        case CDISASM_X86_NAME_LEAVE:
            original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
            size = xxemul_x86_mode_size(emulator);
            emulator->x86.gpr[XXEMUL_X86_RSP] = emulator->x86.gpr[XXEMUL_X86_RBP] & xxemul_x86_stack_mask(emulator);
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_pop_width_tracked(emulator, &right, size, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) emulator->x86.gpr[XXEMUL_X86_RBP] = right;
            else status = xxemul_x86_dos_stack_fault(emulator, status, page_fault_error, original_sp, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_ENTER:
            if (instruction->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            {
                uint64_t allocation;
                uint64_t nesting;
                uint64_t frame_pointer;
                uint64_t frame_sp;
                uint64_t mask = xxemul_x86_stack_mask(emulator);
                unsigned index;
                size = xxemul_x86_mode_size(emulator);
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &allocation);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &nesting);
                if (status != XXEMUL_STATUS_OK) return status;
                nesting &= 31u;
                frame_pointer = emulator->x86.gpr[XXEMUL_X86_RBP] & mask;
                status = xxemul_x86_push_width(emulator, frame_pointer, size);
                if (status != XXEMUL_STATUS_OK) return status;
                frame_sp = emulator->x86.gpr[XXEMUL_X86_RSP] & mask;
                for (index = 1u; index < nesting; ++index) {
                    uint64_t address;
                    uint64_t value;
                    frame_pointer = (frame_pointer - size) & mask;
                    address = frame_pointer;
                    if (emulator->dos_mode) {
                        status = xxemul_x86_dos_address(emulator, XXEMUL_X86_SS, frame_pointer, size, &address);
                        if (status != XXEMUL_STATUS_OK) return status;
                    }
                    status = xxemul_x86_guest_load_integer(emulator, address, size, &value);
                    if (status != XXEMUL_STATUS_OK) return status;
                    status = xxemul_x86_push_width(emulator, value, size);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                if (nesting != 0u) {
                    status = xxemul_x86_push_width(emulator, frame_sp, size);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                emulator->x86.gpr[XXEMUL_X86_RBP] = (emulator->x86.gpr[XXEMUL_X86_RBP] & ~mask) | frame_sp;
                emulator->x86.gpr[XXEMUL_X86_RSP] = (emulator->x86.gpr[XXEMUL_X86_RSP] - (uint16_t)allocation) & mask;
            }
            break;
        case CDISASM_X86_NAME_INT1:
            /* INT1 (ICEBP / single-step trap): in DOS mode treat as NOP. */
            if (emulator->windows) {
                emulator->windows_exception_code = UINT32_C(0x80000004);
                emulator->x86_debug[4] |= UINT64_C(0x4000);
                status = XXEMUL_STATUS_BREAKPOINT;
            } else if (emulator->dos_mode) {
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case CDISASM_X86_NAME_INT3:
        case CDISASM_X86_NAME_INT:
            if (instruction->name_id == CDISASM_X86_NAME_INT3) {
                /* In DOS, INT3 goes through vector 3 like real hardware (debuggers hook it there). */
                if (emulator->debug_traps && !emulator->dos_mode) {
                    status = XXEMUL_STATUS_BREAKPOINT;
                    break;
                }
                if (emulator->windows) {
                    status = XXEMUL_STATUS_BREAKPOINT;
                    break;
                }
                if (!emulator->dos_mode) {
                    status = emulator->debug_traps ? XXEMUL_STATUS_BREAKPOINT : XXEMUL_STATUS_HALTED;
                    if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
                    break;
                }
                right = 3u;
            } else {
                if (instruction->operand_count < 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            if (emulator->windows) {
                if (right == 3u) status = XXEMUL_STATUS_BREAKPOINT;
                else if (right == 1u) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000005)); /* DPL0 gate: #GP -> access violation */
                else return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000096));
                break;
            }
            if (right == 3u && emulator->debug_traps && !emulator->dos_mode) {
                status = XXEMUL_STATUS_BREAKPOINT;
                break;
            }
#if XXEMUL_ENABLE_MSDOS
            /* In DOS mode, INT 3 goes through the IVT like any other interrupt.
               If the IVT entry is zero (no handler installed), treat as NOP. */
            if (emulator->dos_mode && (emulator->dos_cr0 & 1u) != 0u) {
                if (right > 0xffu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                if (emulator->dos_dpmi_next_selector != 0u && xxemul_x86_dpmi_default_vector(emulator, (uint8_t)right)) {
                    status = xxemul_dpmi_reflect_interrupt(emulator, (uint8_t)right);
                    break;
                }
                status = xxemul_x86_dos_interrupt_gate(emulator, (uint8_t)right, (uint32_t)next_ip, XXEMUL_X86_GATE_SOFTWARE, 0u, &next_ip);
                break;
            }
            if (emulator->dos_mode && right <= 0xffu) {
                uint64_t vector_offset;
                uint64_t vector_segment;
                status = xxemul_load_integer(emulator, right * 4u, 2u, &vector_offset);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_load_integer(emulator, right * 4u + 2u, 2u, &vector_segment);
                if (status != XXEMUL_STATUS_OK) return status;
                if ((right == 0x21u || right == 0x15u || right == 0x16u || right == 0x2fu || right == 0x33u) && vector_segment == XXEMUL_DOS_ROM_SEGMENT &&
                    xxemul_x86_dos_rom_vector(vector_offset) == right) {
                    /* The native service returns synchronously, but a real
                     * INT leaves its frame in the guest stack below SP. */
                    original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
                    status = xxemul_x86_push_real_mode_interrupt_frame(emulator, next_ip);
                    if (status != XXEMUL_STATUS_OK) return status;
                    emulator->x86.gpr[XXEMUL_X86_RSP] = original_sp;
                    emulator->dos_int21_frame = right == 0x21u ? UINT32_C(0x10000) | (uint16_t)(original_sp - 6u) : 0u;
                    status = right == 0x21u ? xxemul_msdos_interrupt(emulator, 0x21u) : xxemul_bios_interrupt(emulator, (uint8_t)right);
                    emulator->dos_int21_frame = 0u;
                    break;
                }
                if (vector_offset != 0u || vector_segment != 0u || right == 0x21u) {
                    status = xxemul_x86_push_width(emulator, emulator->x86.flags, 2u);
                    if (status != XXEMUL_STATUS_OK) return status;
                    status = xxemul_x86_push_width(emulator, emulator->x86.segment[XXEMUL_X86_CS], 2u);
                    if (status != XXEMUL_STATUS_OK) return status;
                    status = xxemul_x86_push_width(emulator, next_ip, 2u);
                    if (status != XXEMUL_STATUS_OK) return status;
                    status = xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)vector_segment);
                    if (status != XXEMUL_STATUS_OK) return status;
                    emulator->x86.flags &= ~(XXEMUL_X86_FLAG_IF | XXEMUL_X86_FLAG_TF);
                    next_ip = (uint16_t)vector_offset;
                    break;
                }
                if (right == 3u && vector_offset == 0u && vector_segment == 0u) {
                    /* A guest handler takes precedence. With no handler, only a
                     * debugger that requested traps should see this stop. */
                    status = emulator->debug_traps ? XXEMUL_STATUS_BREAKPOINT : XXEMUL_STATUS_OK;
                    break;
                }
                if (right == 0x25u || right == 0x26u) {
                    /* Absolute disk services return with the original FLAGS still on the stack. */
                    status = xxemul_x86_push_width(emulator, emulator->x86.flags, 2u);
                    if (status == XXEMUL_STATUS_OK) status = xxemul_dos_absolute_disk(emulator, right == 0x26u);
                    break;
                }
            }
#endif

            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#if XXEMUL_ENABLE_ELF
            if (emulator->linux_process != NULL && right == 0x80u) {
                status = xxemul_linux_dispatch(emulator->linux_process);
                if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
                break;
            }
#endif
#if XXEMUL_ENABLE_WINDOWS
            if (emulator->windows != NULL && right == 0x29u) {
                fprintf(stderr, "[xxemul] Windows __fastfail (code 0x%llx)\n", (unsigned long long)emulator->x86.gpr[XXEMUL_X86_RCX]);
                status = XXEMUL_STATUS_HALTED;
                emulator->halted = 1;
                break;
            }
#endif
#if XXEMUL_ENABLE_MSDOS
            if (emulator->dos_mode)
                status = (right == 0x20u || right == 0x21u || right == 0x27u || right == 0x29u) ? xxemul_msdos_interrupt(emulator, (uint8_t)right)
                                                                              : xxemul_bios_interrupt(emulator, (uint8_t)right);
#endif
            break;
        case CDISASM_X86_NAME_IRET:
        case CDISASM_X86_NAME_IRETD:
#if XXEMUL_ENABLE_MSDOS
            if (!emulator->dos_mode) {
                /* IRET is privileged in user mode: real Windows raises #GP.
                 * Deliver it to the guest's SEH instead of aborting the stub
                 * (SVK Protector executes IRET with a junk frame). */
                if (emulator->windows) return xxemul_x86_windows_fault(emulator, UINT32_C(0xc0000096));
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if ((emulator->dos_cr0 & 1u) != 0u) {
                size = instruction->name_id == CDISASM_X86_NAME_IRETD ? 4u : 2u;
                if (size != 2u && size != 4u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                if (emulator->dos_dpmi_next_selector && emulator->x86.segment[XXEMUL_X86_CS] == XXEMUL_DPMI_HOST_SELECTOR && current_ip >= XXEMUL_DPMI_HOST_VECTOR_BASE &&
                    current_ip < XXEMUL_DPMI_HOST_VECTOR_BASE + 256u * 4u && (current_ip - XXEMUL_DPMI_HOST_VECTOR_BASE) % 4u == 0u) {
                    status = xxemul_x86_dpmi_host_thunk(emulator, (uint8_t)((current_ip - XXEMUL_DPMI_HOST_VECTOR_BASE) / 4u), size);
                    if (status != XXEMUL_STATUS_OK) break;
                    if (emulator->dos_context_transfer) break;
                }
                status = xxemul_x86_dos_protected_iret(emulator, size, &next_ip);
                break;
            }
            if (instruction->name_id == CDISASM_X86_NAME_IRETD) {
                uint64_t frame[3], saved_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
                for (unsigned index = 0u; index < 3u; ++index) {
                    status = xxemul_x86_pop_width(emulator, frame + index, 4u);
                    if (status != XXEMUL_STATUS_OK) {
                        emulator->x86.gpr[XXEMUL_X86_RSP] = saved_sp;
                        return status;
                    }
                }
                if (frame[0] > UINT16_MAX) {
                    emulator->x86.gpr[XXEMUL_X86_RSP] = saved_sp;
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                }
                status = xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)frame[1]);
                if (status != XXEMUL_STATUS_OK) {
                    emulator->x86.gpr[XXEMUL_X86_RSP] = saved_sp;
                    return status;
                }
                emulator->x86.flags = (frame[2] & UINT64_C(0x257fd5)) | (emulator->x86.flags & UINT64_C(0x1a0000)) | UINT64_C(2);
                next_ip = frame[0];
                break;
            }
            if (emulator->x86.segment[XXEMUL_X86_CS] == XXEMUL_DOS_ROM_SEGMENT) {
                if (current_ip == XXEMUL_DOS_INT09_THUNK_OFFSET) xxemul_dos_keyboard_irq_chain(emulator);
                uint8_t vector = xxemul_x86_dos_rom_vector(current_ip);
                if (vector) {
                    status = xxemul_x86_dos_host_thunk(emulator, vector);
                    if (status != XXEMUL_STATUS_OK) break;
                    if (emulator->dos_context_transfer) break;
                }
            }
            status = xxemul_x86_pop_width(emulator, &target, 2u);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_pop_width(emulator, &right, 2u);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)right);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_x86_pop_width(emulator, &right, 2u);
            if (status != XXEMUL_STATUS_OK) return status;
            emulator->x86.flags = (uint16_t)right | UINT64_C(2);
            next_ip = (uint16_t)target;
            break;
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        case CDISASM_X86_NAME_SYSCALL:
            if (emulator->mode != XXEMUL_MODE_X86_64) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#if XXEMUL_ENABLE_WINDOWS
            if (emulator->windows) {
                status = xxemul_windows_syscall(emulator->windows, &next_ip, info);
                break;
            }
#endif
#if XXEMUL_ENABLE_DARWIN
            if (emulator->darwin) {
                status = xxemul_darwin_handle_syscall(emulator->darwin, next_ip);
                break;
            }
#endif
#if XXEMUL_ENABLE_ELF
            if (emulator->linux_process == NULL) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            emulator->x86.gpr[XXEMUL_X86_RCX] = next_ip;
            emulator->x86.gpr[XXEMUL_X86_R11] = emulator->x86.flags;
            status = xxemul_linux_dispatch(emulator->linux_process);
            if (status == XXEMUL_STATUS_HALTED) emulator->halted = 1;
            break;
#else
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        case CDISASM_X86_NAME_SMSW:
            if (instruction->operand_count < 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (emulator->dos_mode) {
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, emulator->dos_cr0 | 0x10u);
                break;
            }
            if (!emulator->windows && !emulator->linux_process) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* User-mode SMSW is legal at CPL 3 (unless CR4.UMIP); CPU-level
             * probes in Armadillo's Security module read CR0.PE through it.
             * Model a flat paged protected-mode CR0. */
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, UINT32_C(0x80050033));
            break;
        case CDISASM_X86_NAME_XLATB: {
            uint64_t address;
            uint64_t value;

            address = (emulator->x86.gpr[XXEMUL_X86_RBX] + (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX]) & xxemul_x86_operand_address_mask(emulator, instruction);
            if (emulator->dos_mode) {
                status = xxemul_x86_dos_address(emulator, (uint8_t)(xlat_segment - CDISASM_X86_REG_ES), address, 1u, &address);
                if (status != XXEMUL_STATUS_OK) break;
            } else {
                cdisasm_x86_operand memory = {0};
                memory.segment_reg = xlat_segment;
                address = xxemul_x86_flat_segment_address(emulator, &memory, address);
            }
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_guest_load_integer_tracked(emulator, address, 1u, &value, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | value;
            } else {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            }
        } break;
        case CDISASM_X86_NAME_SALC:
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | ((emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u ? 0xffu : 0u);
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_LAR:
        case CDISASM_X86_NAME_LSL:
        case CDISASM_X86_NAME_VERR:
        case CDISASM_X86_NAME_VERW: {
            int verify_read = instruction->name_id == CDISASM_X86_NAME_VERR;
            int verify_write = instruction->name_id == CDISASM_X86_NAME_VERW;
            int verify = verify_read || verify_write;
            unsigned source = verify ? 0u : 1u;
            if (!emulator->dos_mode) {
                /* Windows user mode: model the flat 32-bit user descriptors
                 * (CS=0x1B, DS/SS=0x23, FS=0x3B). Protectors read their
                 * limits/access rights as an anti-VM check. */
                uint32_t selector, table_index, value = 0u;
                int valid;
                if (!emulator->windows || instruction->operand_count != source + 1u ||
                    (instruction->opcode[source].type != CDISASM_OPERAND_REGISTER && instruction->opcode[source].type != CDISASM_OPERAND_MEMORY))
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[source], next_ip, &right);
                if (status != XXEMUL_STATUS_OK) return status;
                selector = (uint32_t)(right & 0xffffu);
                table_index = selector & 0xfff8u;
                valid = table_index != 0u && table_index <= 0x38u;
                if (valid && !verify) {
                    if (instruction->name_id == CDISASM_X86_NAME_LSL) value = 0xffffffffu;
                    else if (table_index == 0x18u) value = 0x00cffb00u;
                    else value = 0x00cff300u;
                    status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, value);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_ZF) | (valid ? XXEMUL_X86_FLAG_ZF : 0u);
                status = XXEMUL_STATUS_OK;
                break;
            }
            if ((emulator->dos_cr0 & 1u) == 0u || (emulator->x86.flags & XXEMUL_X86_FLAG_VM) != 0u) {
                /* Real and virtual-8086 mode: the CPU raises #UD. DOS extenders (DOS/32A) probe the mode this way. */
                status = xxemul_x86_dos_fault_interrupt(emulator, 6u, current_ip, &next_ip);
                break;
            }
            if (instruction->operand_count != source + 1u ||
                (instruction->opcode[source].type != CDISASM_OPERAND_REGISTER && instruction->opcode[source].type != CDISASM_OPERAND_MEMORY))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (verify ? (instruction->opcode[source].size != 2u || (instruction->opcode_flags & CDISASM_PREFIX_LOCK) != 0u)
                       : (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u)))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[source], next_ip, &right, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            {
                uint16_t selector = (uint16_t)right;
                uint32_t index = selector & ~7u;
                uint32_t table_limit = (selector & 4u) != 0u ? emulator->dos_ldtr_limit : emulator->dos_gdtr_limit;
                uint8_t descriptor[8];
                uint8_t access;
                uint8_t type;
                uint8_t dpl;
                uint8_t cpl = emulator->x86.segment[XXEMUL_X86_CS] & 3u;
                uint32_t descriptor_address;
                int valid = 0;

                if ((selector & ~3u) != 0u && ((selector & 4u) == 0u || emulator->dos_ldtr_selector != 0u) && index <= table_limit && table_limit - index >= 7u) {
                    status = xxemul_x86_dos_read_descriptor_tracked(emulator, selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                                                    descriptor, &descriptor_address, &page_fault_error);
                    if (status != XXEMUL_STATUS_OK) {
                        status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                        break;
                    }
                    access = descriptor[5];
                    type = access & 0x0fu;
                    dpl = (access >> 5u) & 3u;
                    if (verify_read) valid = (access & 0x10u) != 0u && ((type & 8u) == 0u || (type & 2u) != 0u);
                    else if (verify_write) valid = (access & 0x1au) == 0x12u;
                    else valid = (access & 0x10u) != 0u || type == 1u || type == 2u || type == 3u || type == 9u || type == 11u;
                    if ((access & 0x1cu) != 0x1cu && (cpl > dpl || (selector & 3u) > dpl)) valid = 0;
                    if (valid && !verify) {
                        status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip,
                                                          instruction->name_id == CDISASM_X86_NAME_LAR
                                                              ? ((uint32_t)descriptor[5] << 8u) | ((uint32_t)descriptor[6] & 0xf0u) << 16u
                                                              : xxemul_x86_dos_descriptor_limit(descriptor));
                        if (status != XXEMUL_STATUS_OK) break;
                    }
                }
                emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_ZF) | (valid ? XXEMUL_X86_FLAG_ZF : 0u);
                status = XXEMUL_STATUS_OK;
            }
            break;
        }
        case CDISASM_X86_NAME_LGDT:
        case CDISASM_X86_NAME_LIDT:
            if (!emulator->dos_mode || instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY || instruction->opcode[0].size != 6u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            if ((instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) == 0u && emulator->mode == XXEMUL_MODE_X86_16) right &= UINT64_C(0xffffffffff);
            if (instruction->name_id == CDISASM_X86_NAME_LGDT) {
                emulator->dos_gdtr_limit = (uint16_t)right;
                emulator->dos_gdtr_base = (uint32_t)(right >> 16u);
            } else {
                emulator->dos_idtr_limit = (uint16_t)right;
                emulator->dos_idtr_base = (uint32_t)(right >> 16u);
            }
            break;
        case CDISASM_X86_NAME_SGDT:
        case CDISASM_X86_NAME_SIDT: {
            cdisasm_x86_operand destination;
            uint64_t address;
            uint8_t bytes[10] = {0};
            uint32_t base;
            uint16_t limit;
            unsigned i;
            if ((instruction->opcode_flags & CDISASM_PREFIX_LOCK) != 0u || instruction->operand_count != 1u || instruction->opcode[0].type != CDISASM_OPERAND_MEMORY)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* The flat native CPU shares the stored virtual descriptor state
             * with DOS. A fresh instance has zero tables; no host addresses or
             * protector-specific values are synthesized. Bases are currently
             * 32-bit, zero-extended in the architectural 10-byte long-mode form.
             * Legacy stores retain the existing six-byte DOS behavior. */
            base = instruction->name_id == CDISASM_X86_NAME_SGDT ? emulator->dos_gdtr_base : emulator->dos_idtr_base;
            limit = instruction->name_id == CDISASM_X86_NAME_SGDT ? emulator->dos_gdtr_limit : emulator->dos_idtr_limit;
            destination = instruction->opcode[0];
            destination.size = emulator->mode == XXEMUL_MODE_X86_64 ? 10u : 6u;
            bytes[0] = (uint8_t)limit;
            bytes[1] = (uint8_t)(limit >> 8u);
            for (i = 0u; i < 4u; ++i) bytes[i + 2u] = (uint8_t)(base >> (i * 8u));
            status = xxemul_x86_effective_address(emulator, instruction, &destination, next_ip, &address);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_guest_memory(emulator, address, bytes, destination.size, 1);
        } break;
        case CDISASM_X86_NAME_LMSW:
            if (!emulator->dos_mode || instruction->operand_count != 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            right = (emulator->dos_cr0 & ~UINT32_C(0x0f)) | (right & 0x0eu) | (emulator->dos_cr0 & 1u) | (right & 1u);
            status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_CR0, right);
            break;
        case CDISASM_X86_NAME_CLTS:
            if (!emulator->dos_mode) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            emulator->dos_cr0 &= ~UINT32_C(8);
            status = XXEMUL_STATUS_OK;
            break;
        case CDISASM_X86_NAME_LLDT:
            if (!emulator->dos_mode || (emulator->dos_cr0 & 1u) == 0u || (emulator->x86.segment[XXEMUL_X86_CS] & 3u) != 0u ||
                (emulator->x86.flags & XXEMUL_X86_FLAG_VM) != 0u || instruction->operand_count != 1u ||
                (instruction->opcode_flags & CDISASM_PREFIX_LOCK) != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            {
                uint16_t selector = (uint16_t)right;
                uint32_t base = 0u, limit = 0u;
                if ((selector & ~3u) != 0u) {
                    uint8_t descriptor[8];
                    uint32_t address;
                    if ((selector & 4u) != 0u) return XXEMUL_STATUS_ADDRESS_FAULT;
                    status = xxemul_x86_dos_read_descriptor(emulator, selector, 0u, 0u, 0u, descriptor, &address);
                    if (status != XXEMUL_STATUS_OK) return status;
                    if ((descriptor[5] & 0x9fu) != 0x82u) return XXEMUL_STATUS_ADDRESS_FAULT;
                    base = xxemul_x86_dos_descriptor_base(descriptor);
                    limit = xxemul_x86_dos_descriptor_limit(descriptor);
                } else selector = 0u;
                emulator->dos_ldtr_selector = selector;
                emulator->dos_ldtr_base = base;
                emulator->dos_ldtr_limit = limit;
            }
            break;
        case CDISASM_X86_NAME_LTR:
            if (!emulator->dos_mode || (emulator->dos_cr0 & 1u) == 0u || (emulator->x86.segment[XXEMUL_X86_CS] & 3u) != 0u || instruction->operand_count != 1u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            {
                uint16_t selector = (uint16_t)right;
                uint32_t index = selector & ~7u;
                uint8_t descriptor[8];
                uint8_t access;
                uint32_t limit;

                if ((selector & 4u) != 0u || index == 0u || index > emulator->dos_gdtr_limit || emulator->dos_gdtr_limit - index < 7u) return XXEMUL_STATUS_ADDRESS_FAULT;
                status = xxemul_x86_guest_memory(emulator, (uint64_t)emulator->dos_gdtr_base + index, descriptor, sizeof(descriptor), 0);
                if (status != XXEMUL_STATUS_OK) return status;
                access = descriptor[5];
                if ((access & 0x9fu) != 0x89u && (access & 0x9fu) != 0x81u) return XXEMUL_STATUS_ADDRESS_FAULT;
                limit = (uint32_t)descriptor[0] | ((uint32_t)descriptor[1] << 8u) | (((uint32_t)descriptor[6] & 15u) << 16u);
                if ((descriptor[6] & 0x80u) != 0u) limit = (limit << 12u) | 0xfffu;
                if (limit < ((access & 8u) != 0u ? 0x67u : 0x2bu)) return XXEMUL_STATUS_ADDRESS_FAULT;
                access |= 2u;
                status = xxemul_x86_guest_memory(emulator, (uint64_t)emulator->dos_gdtr_base + index + 5u, &access, 1u, 1);
                if (status != XXEMUL_STATUS_OK) return status;
                emulator->dos_tr_selector = selector;
                emulator->dos_tr_limit = limit;
                emulator->dos_tr_base = (uint32_t)descriptor[2] | ((uint32_t)descriptor[3] << 8u) | ((uint32_t)descriptor[4] << 16u) | ((uint32_t)descriptor[7] << 24u);
            }
            break;
        case CDISASM_X86_NAME_SLDT:
        case CDISASM_X86_NAME_STR: {
            cdisasm_x86_operand destination;
            if ((instruction->opcode_flags & CDISASM_PREFIX_LOCK) != 0u || instruction->operand_count != 1u ||
                (instruction->opcode[0].type != CDISASM_OPERAND_REGISTER && instruction->opcode[0].type != CDISASM_OPERAND_MEMORY))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (instruction->name_id == CDISASM_X86_NAME_SLDT && emulator->dos_mode &&
                ((emulator->dos_cr0 & 1u) == 0u || (emulator->x86.flags & XXEMUL_X86_FLAG_VM) != 0u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            destination = instruction->opcode[0];
            /* Memory always receives exactly a selector word. Register writes
             * follow the decoded width: AX preserves upper bits; EAX and RAX
             * zero-extend, choosing deterministic modern-CPU semantics. */
            if (destination.type == CDISASM_OPERAND_MEMORY) destination.size = 2u;
            status = xxemul_x86_write_operand(emulator, instruction, &destination, next_ip,
                                              instruction->name_id == CDISASM_X86_NAME_SLDT ? emulator->dos_ldtr_selector : emulator->dos_tr_selector);
        } break;
        case CDISASM_X86_NAME_CBW: status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_AX, xxemul_sign_extend(emulator->x86.gpr[XXEMUL_X86_RAX], 1u)); break;
        case CDISASM_X86_NAME_CWDE: status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_EAX, xxemul_sign_extend(emulator->x86.gpr[XXEMUL_X86_RAX], 2u)); break;
        case CDISASM_X86_NAME_CDQE: status = xxemul_x86_write_register(emulator, CDISASM_X86_REG_RAX, xxemul_sign_extend(emulator->x86.gpr[XXEMUL_X86_RAX], 4u)); break;
        case CDISASM_X86_NAME_CWD:
        case CDISASM_X86_NAME_CDQ:
        case CDISASM_X86_NAME_CQO:
            size = instruction->name_id == CDISASM_X86_NAME_CWD ? 2u : instruction->name_id == CDISASM_X86_NAME_CDQ ? 4u : 8u;
            right = (emulator->x86.gpr[XXEMUL_X86_RAX] & (UINT64_C(1) << (size * 8u - 1u))) != 0u ? xxemul_mask_for_size(size) : 0u;
            status = xxemul_x86_write_register(emulator, size == 2u ? CDISASM_X86_REG_DX : size == 4u ? CDISASM_X86_REG_EDX : CDISASM_X86_REG_RDX, right);
            break;
        case CDISASM_X86_NAME_HLT:
            if (emulator->dos_mode && emulator->dos_hlt_waits && (emulator->x86.flags & XXEMUL_X86_FLAG_IF)) {
                emulator->dos_hlt_waiting = 1u;
                break;
            }
            emulator->halted = 1;
            status = XXEMUL_STATUS_HALTED;
            break;
        case CDISASM_X86_NAME_MOV:
        case CDISASM_X86_NAME_MOVABS:
            if (instruction->operand_count < 2u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[1], next_ip, &right, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, right, &page_fault_error);
            }
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_MOVSX:
        case CDISASM_X86_NAME_MOVSXD:
        case CDISASM_X86_NAME_MOVZX:
            if (instruction->operand_count < 2u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status == XXEMUL_STATUS_OK && instruction->name_id != CDISASM_X86_NAME_MOVZX) {
                right = xxemul_sign_extend(right, instruction->opcode[1].size);
            }
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            }
            break;
        case CDISASM_X86_NAME_LEA:
            if (instruction->operand_count < 2u || instruction->opcode[1].type != CDISASM_OPERAND_MEMORY) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            status = xxemul_x86_effective_offset(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            }
            break;
        case CDISASM_X86_NAME_LDS:
        case CDISASM_X86_NAME_LES:
        case CDISASM_X86_NAME_LFS:
        case CDISASM_X86_NAME_LGS:
        case CDISASM_X86_NAME_LSS:
            if (instruction->operand_count < 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER || instruction->opcode[1].type != CDISASM_OPERAND_MEMORY ||
                (instruction->opcode[0].size != 2u && instruction->opcode[0].size != 4u) || instruction->opcode[1].size != instruction->opcode[0].size + 2u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            size = instruction->opcode[0].size;
            {
                uint8_t segment_index = instruction->name_id == CDISASM_X86_NAME_LDS   ? XXEMUL_X86_DS
                                        : instruction->name_id == CDISASM_X86_NAME_LES ? XXEMUL_X86_ES
                                        : instruction->name_id == CDISASM_X86_NAME_LFS ? XXEMUL_X86_FS
                                        : instruction->name_id == CDISASM_X86_NAME_LGS ? XXEMUL_X86_GS
                                                                                      : XXEMUL_X86_SS;
                /* The segment load can fault: do it before the offset
                 * register is written so a fault leaves both unchanged. */
                if (emulator->dos_mode || emulator->x86_segmented) {
                    status = xxemul_x86_load_dos_segment(emulator, segment_index, (uint16_t)(right >> (size * 8u)));
                    if (status != XXEMUL_STATUS_OK) break;
                } else {
                    emulator->x86.segment[segment_index] = (uint16_t)(right >> (size * 8u));
                }
            }
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right & xxemul_mask_for_size(size));
            break;
        case CDISASM_X86_NAME_ADD:
        case CDISASM_X86_NAME_ADC:
        case CDISASM_X86_NAME_SUB:
        case CDISASM_X86_NAME_SBB:
        case CDISASM_X86_NAME_AND:
        case CDISASM_X86_NAME_OR:
        case CDISASM_X86_NAME_XOR:
        case CDISASM_X86_NAME_CMP:
        case CDISASM_X86_NAME_TEST:
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_binary(emulator, instruction, next_ip, instruction->name_id, &page_fault_error);
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_INC:
        case CDISASM_X86_NAME_DEC:
            if (instruction->operand_count < 1u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            size = instruction->opcode[0].size;
            if (size == 0u || size > 8u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &left, &page_fault_error);
            if (status != XXEMUL_STATUS_OK) {
                status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
                break;
            }
            saved_cf = emulator->x86.flags & XXEMUL_X86_FLAG_CF;
            page_fault_error = UINT32_MAX;
            if (instruction->name_id == CDISASM_X86_NAME_INC) {
                right = (left + UINT64_C(1)) & xxemul_mask_for_size(size);
                status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, right, &page_fault_error);
                if (status == XXEMUL_STATUS_OK) {
                    xxemul_x86_set_add_flags(emulator, left, 1u, right, size);
                }
            } else {
                right = (left - UINT64_C(1)) & xxemul_mask_for_size(size);
                status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, right, &page_fault_error);
                if (status == XXEMUL_STATUS_OK) {
                    xxemul_x86_set_sub_flags(emulator, left, 1u, right, size);
                }
            }
            if (status == XXEMUL_STATUS_OK) {
                emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | saved_cf;
            }
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_PUSH:
            if (instruction->operand_count < 1u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            size = xxemul_x86_mode_size(emulator);
            if ((instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) != 0u) size = size == 2u ? 4u : 2u;
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_read_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, &right, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_push_width_tracked(emulator, right, size, &page_fault_error);
            }
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_POP:
            if (instruction->operand_count < 1u) {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            size = xxemul_x86_mode_size(emulator);
            if ((instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) != 0u) size = size == 2u ? 4u : 2u;
            original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_pop_width_tracked(emulator, &right, size, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_write_operand_tracked(emulator, instruction, &instruction->opcode[0], next_ip, right, &page_fault_error);
            }
            status = xxemul_x86_dos_stack_fault(emulator, status, page_fault_error, original_sp, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_CALL:
        case CDISASM_X86_NAME_CALL_NEAR:
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_branch_target_tracked(emulator, instruction, next_ip, &target, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                status = xxemul_x86_push_width_tracked(emulator, next_ip, xxemul_x86_mode_size(emulator), &page_fault_error);
            }
            if (status == XXEMUL_STATUS_OK) {
                next_ip = target & xxemul_x86_address_mask(emulator);
            }
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_CALL_FAR:
        case CDISASM_X86_NAME_JMP_FAR:
            if (instruction->operand_count == 1u && instruction->opcode[0].type == CDISASM_OPERAND_MEMORY &&
                (instruction->opcode[0].size == 4u || instruction->opcode[0].size == 6u)) {
                size = (uint8_t)(instruction->opcode[0].size - 2u);
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
            } else if (instruction->operand_count == 2u && instruction->opcode[0].type == CDISASM_OPERAND_IMMEDIATE &&
                       instruction->opcode[1].type == CDISASM_OPERAND_IMMEDIATE && (instruction->opcode[0].size == 2u || instruction->opcode[0].size == 4u) &&
                       instruction->opcode[1].size == 2u) {
                /* cdisasm represents an immediate far pointer as offset,
                 * then selector, with operand-size overrides already applied. */
                size = instruction->opcode[0].size;
                right = (instruction->opcode[0].imm & xxemul_mask_for_size(size)) | ((instruction->opcode[1].imm & UINT64_C(0xffff)) << (size * 8u));
                status = XXEMUL_STATUS_OK;
            } else {
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (status != XXEMUL_STATUS_OK) return status;
            target = right & xxemul_mask_for_size(size);
            right >>= size * 8u;
            if (emulator->dos_mode && (emulator->dos_cr0 & 1u) != 0u) {
                uint8_t descriptor[8];
                uint32_t descriptor_address;
                uint8_t type;

                status = xxemul_x86_dos_read_descriptor(emulator, (uint16_t)right, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit,
                                                        descriptor, &descriptor_address);
                if (status != XXEMUL_STATUS_OK) return status;
                type = descriptor[5] & 0x1fu;
                if (type == 9u || type == 11u) {
                    if (instruction->name_id != CDISASM_X86_NAME_JMP_FAR) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    status = xxemul_x86_dos_task_jump(emulator, (uint16_t)right, (uint32_t)next_ip, &next_ip);
                    break;
                }
                if (type == 4u || type == 12u) {
                    status = xxemul_x86_dos_call_gate(emulator, descriptor, (uint16_t)right, instruction->name_id == CDISASM_X86_NAME_CALL_FAR, (uint32_t)next_ip, &next_ip);
                    break;
                }
            }
            original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
            if (instruction->name_id == CDISASM_X86_NAME_CALL_FAR) {
                /* Validate the target descriptor before the return address is
                 * pushed, and undo the pushes when a later step faults, so a
                 * restarted far CALL never pushes CS:IP twice. */
                if (emulator->dos_mode || emulator->x86_segmented) {
                    xxemul_x86_segment_cache target_cache;
                    status = xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)right, emulator->dos_ldtr_selector, emulator->dos_ldtr_base,
                                                           emulator->dos_ldtr_limit, &target_cache);
                }
                if (status == XXEMUL_STATUS_OK) status = xxemul_x86_push_width(emulator, emulator->x86.segment[XXEMUL_X86_CS], size);
                if (status == XXEMUL_STATUS_OK) status = xxemul_x86_push_width(emulator, next_ip, size);
            }
            if (status == XXEMUL_STATUS_OK) {
                if (emulator->dos_mode || emulator->x86_segmented) {
                    status = xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)right);
                } else {
                    emulator->x86.segment[XXEMUL_X86_CS] = (uint16_t)right;
                }
                if (status == XXEMUL_STATUS_OK) next_ip = target;
            }
            if (status != XXEMUL_STATUS_OK) emulator->x86.gpr[XXEMUL_X86_RSP] = original_sp;
            break;
        case CDISASM_X86_NAME_RET:
        case CDISASM_X86_NAME_RET_NEAR:
        case CDISASM_X86_NAME_RETF: {
            uint64_t discard = 0u;
            original_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
            target = 0u;
            size = xxemul_x86_mode_size(emulator);
            if ((instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) != 0u && emulator->mode != XXEMUL_MODE_X86_64) size = size == 2u ? 4u : 2u;
            page_fault_error = UINT32_MAX;
            if (instruction->operand_count != 0u) status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &discard);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_pop_width_tracked(emulator, &target, size, &page_fault_error);
            if (status == XXEMUL_STATUS_OK && instruction->name_id == CDISASM_X86_NAME_RETF) {
                status = xxemul_x86_pop_width_tracked(emulator, &right, size, &page_fault_error);
#if XXEMUL_ENABLE_MSDOS
                if (status == XXEMUL_STATUS_OK && emulator->dos_mode && (emulator->dos_cr0 & 1u) != 0u && (right & 3u) > (emulator->x86.segment[XXEMUL_X86_CS] & 3u)) {
                    status = xxemul_x86_dos_outer_retf(emulator, (uint16_t)right, target, size, (uint16_t)discard, &page_fault_error);
                    discard = 0u;
                } else
#endif
                if (status == XXEMUL_STATUS_OK) {
                    if (emulator->dos_mode || emulator->x86_segmented) {
                        status = xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)right);
                    } else {
                        emulator->x86.segment[XXEMUL_X86_CS] = (uint16_t)right;
                    }
                }
            }
            if (status == XXEMUL_STATUS_OK && discard != 0u) {
                emulator->x86.gpr[XXEMUL_X86_RSP] = (emulator->x86.gpr[XXEMUL_X86_RSP] + (uint16_t)discard) & xxemul_x86_stack_mask(emulator);
            }
            if (status == XXEMUL_STATUS_OK) {
                next_ip = target & xxemul_x86_address_mask(emulator);
            }
            status = xxemul_x86_dos_stack_fault(emulator, status, page_fault_error, original_sp, current_ip, &next_ip);
            break;
        }
        case CDISASM_X86_NAME_JMP:
            page_fault_error = UINT32_MAX;
            status = xxemul_x86_branch_target_tracked(emulator, instruction, next_ip, &target, &page_fault_error);
            if (status == XXEMUL_STATUS_OK) {
                next_ip = target & xxemul_x86_address_mask(emulator);
            }
            status = xxemul_x86_dos_page_fault(emulator, status, page_fault_error, current_ip, &next_ip);
            break;
        case CDISASM_X86_NAME_LOOP:
        case CDISASM_X86_NAME_LOOPE:
        case CDISASM_X86_NAME_LOOPNE: {
            uint8_t count_size = xxemul_x86_mode_size(emulator);
            uint64_t count_mask;
            uint64_t count;
            int take;
            if ((instruction->opcode_flags & CDISASM_PREFIX_ADDRESS_SIZE) != 0u) count_size = count_size == 2u ? 4u : count_size == 4u ? 2u : 4u;
            count_mask = xxemul_mask_for_size(count_size);
            count = (emulator->x86.gpr[XXEMUL_X86_RCX] - 1u) & count_mask;
            if (emulator->mode == XXEMUL_MODE_X86_64 && count_size == 4u) emulator->x86.gpr[XXEMUL_X86_RCX] = count;
            else emulator->x86.gpr[XXEMUL_X86_RCX] = (emulator->x86.gpr[XXEMUL_X86_RCX] & ~count_mask) | count;
            take = count != 0u;
            if (instruction->name_id == CDISASM_X86_NAME_LOOPE) take = take && (emulator->x86.flags & XXEMUL_X86_FLAG_ZF) != 0u;
            if (instruction->name_id == CDISASM_X86_NAME_LOOPNE) take = take && (emulator->x86.flags & XXEMUL_X86_FLAG_ZF) == 0u;
            status = XXEMUL_STATUS_OK;
            if (take) {
                status = xxemul_x86_branch_target(emulator, instruction, next_ip, &target);
                if (status == XXEMUL_STATUS_OK) next_ip = target & xxemul_x86_address_mask(emulator);
            }
        } break;
        case CDISASM_X86_NAME_SETA:
        case CDISASM_X86_NAME_SETAE:
        case CDISASM_X86_NAME_SETB:
        case CDISASM_X86_NAME_SETBE:
        case CDISASM_X86_NAME_SETE:
        case CDISASM_X86_NAME_SETG:
        case CDISASM_X86_NAME_SETGE:
        case CDISASM_X86_NAME_SETL:
        case CDISASM_X86_NAME_SETLE:
        case CDISASM_X86_NAME_SETNE:
        case CDISASM_X86_NAME_SETNO:
        case CDISASM_X86_NAME_SETNP:
        case CDISASM_X86_NAME_SETNS:
        case CDISASM_X86_NAME_SETO:
        case CDISASM_X86_NAME_SETP:
        case CDISASM_X86_NAME_SETS:
            if (instruction->operand_count < 1u || instruction->opcode[0].size != 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            condition = xxemul_x86_branch_condition(emulator, instruction->name_id);
            if (condition < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, condition != 0 ? 1u : 0u);
            break;
        case CDISASM_X86_NAME_CMOVA:
        case CDISASM_X86_NAME_CMOVAE:
        case CDISASM_X86_NAME_CMOVB:
        case CDISASM_X86_NAME_CMOVBE:
        case CDISASM_X86_NAME_CMOVE:
        case CDISASM_X86_NAME_CMOVG:
        case CDISASM_X86_NAME_CMOVGE:
        case CDISASM_X86_NAME_CMOVL:
        case CDISASM_X86_NAME_CMOVLE:
        case CDISASM_X86_NAME_CMOVNE:
        case CDISASM_X86_NAME_CMOVNO:
        case CDISASM_X86_NAME_CMOVNP:
        case CDISASM_X86_NAME_CMOVNS:
        case CDISASM_X86_NAME_CMOVO:
        case CDISASM_X86_NAME_CMOVP:
        case CDISASM_X86_NAME_CMOVS:
            if (instruction->operand_count < 2u || instruction->opcode[0].type != CDISASM_OPERAND_REGISTER) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[1], next_ip, &right);
            if (status != XXEMUL_STATUS_OK) return status;
            condition = xxemul_x86_branch_condition(emulator, instruction->name_id);
            if (condition < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            /* The destination is written even if the condition is false: a 32-bit
             * register in 64-bit mode then loses its upper half. */
            if (condition == 0) {
                status = xxemul_x86_read_operand(emulator, instruction, &instruction->opcode[0], next_ip, &right);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            status = xxemul_x86_write_operand(emulator, instruction, &instruction->opcode[0], next_ip, right);
            break;
        case CDISASM_X86_NAME_JCXZ:
        case CDISASM_X86_NAME_JECXZ:
        case CDISASM_X86_NAME_JRCXZ:
            size = instruction->name_id == CDISASM_X86_NAME_JCXZ ? 2u : instruction->name_id == CDISASM_X86_NAME_JECXZ ? 4u : 8u;
            status = XXEMUL_STATUS_OK;
            if ((emulator->x86.gpr[XXEMUL_X86_RCX] & xxemul_mask_for_size(size)) == 0u) {
                status = xxemul_x86_branch_target(emulator, instruction, next_ip, &target);
                if (status == XXEMUL_STATUS_OK) next_ip = target & xxemul_x86_address_mask(emulator);
            }
            break;
        default:
            condition = xxemul_x86_branch_condition(emulator, instruction->name_id);
            if (condition < 0) {
                status = xxemul_x86_sse_more(emulator, instruction, next_ip);
                if (status != XXEMUL_STATUS_OK) return status;
                break;
            }
            status = XXEMUL_STATUS_OK;
            if (condition != 0) {
                status = xxemul_x86_branch_target(emulator, instruction, next_ip, &target);
                if (status == XXEMUL_STATUS_OK) {
                    next_ip = target & xxemul_x86_address_mask(emulator);
                }
            }
            break;
    }

instruction_complete:
    if (numeric_x87 && status == XXEMUL_STATUS_OK && next_ip == ((current_ip + instruction->opcode_size) & xxemul_x86_address_mask(emulator)))
        xxemul_x87_commit_numeric(emulator);
    if (status == XXEMUL_STATUS_OK || status == XXEMUL_STATUS_HALTED || status == XXEMUL_STATUS_BREAKPOINT) {
        ++emulator->x86_tsc;
        if (emulator->dos_context_transfer) {
            next_ip = emulator->x86.ip;
            emulator->dos_context_transfer = 0u;
        }
        emulator->x86.ip = next_ip;
        emulator->x86.flags |= UINT64_C(2);
        if (info != NULL) {
            if (emulator->dos_mode || emulator->x86_segmented) (void)xxemul_x86_linear_address(emulator, XXEMUL_X86_CS, next_ip, &info->next_address);
            else info->next_address = next_ip;
        }
    }
#if XXEMUL_ENABLE_MSDOS
    /* TF is sampled at instruction entry. A write to SS suppresses the
     * boundary trap while the caller can still be updating its stack. */
    int writes_ss = (instruction->name_id == CDISASM_X86_NAME_MOV || instruction->name_id == CDISASM_X86_NAME_POP) &&
                    instruction->opcode[0].type == CDISASM_OPERAND_REGISTER && instruction->opcode[0].reg == CDISASM_X86_REG_SS;
    int changes_flags = instruction->name_id == CDISASM_X86_NAME_POPF || instruction->name_id == CDISASM_X86_NAME_POPFD;
    if (status == XXEMUL_STATUS_OK && emulator->dos_mode && single_step && !writes_ss &&
        ((emulator->x86.flags & XXEMUL_X86_FLAG_TF) != 0u || changes_flags) &&
        instruction->name_id != CDISASM_X86_NAME_IRET && instruction->name_id != CDISASM_X86_NAME_IRETD) {
        uint64_t int1_offset = 0u, int1_segment = 0u;
        int int1_installed;
        if ((emulator->dos_cr0 & 1u) != 0u) {
            /* Protected mode: #DB goes through IDT gate 1, never the
             * real-mode IVT. As in real mode, an absent handler (no present
             * gate, or the unhooked DPMI host default) leaves TF ignored. */
            uint8_t int1_gate[8];
            int1_installed =
                emulator->dos_idtr_limit >= 15u &&
                xxemul_x86_guest_memory(emulator, (uint64_t)emulator->dos_idtr_base + 8u, int1_gate, sizeof(int1_gate), XXEMUL_X86_ACCESS_SYSTEM) == XXEMUL_STATUS_OK &&
                (int1_gate[5] & 0x97u) == 0x86u && !(emulator->dos_dpmi_next_selector != 0u && xxemul_x86_dpmi_default_vector(emulator, 1u));
            emulator->dos_pending_page_fault_error = UINT32_MAX;
        } else {
            int1_installed = xxemul_load_integer(emulator, 1u * 4u, 2u, &int1_offset) == XXEMUL_STATUS_OK &&
                             xxemul_load_integer(emulator, 1u * 4u + 2u, 2u, &int1_segment) == XXEMUL_STATUS_OK && (int1_offset != 0u || int1_segment != 0u);
        }
        if (int1_installed) {
            uint64_t tf_target = 0u;
            status = xxemul_x86_dos_fault_interrupt(emulator, 1u, next_ip, &tf_target);
            if (status == XXEMUL_STATUS_OK) {
                emulator->x86.ip = tf_target;
                if (info != NULL) {
                    info->next_address = emulator->dos_segments[XXEMUL_X86_CS].valid
                                             ? (uint64_t)emulator->dos_segments[XXEMUL_X86_CS].base + tf_target
                                             : xxemul_dos_physical(emulator, emulator->x86.segment[XXEMUL_X86_CS], (uint16_t)tf_target);
                }
            } else {
                /* The instruction has completed: a failed trap delivery must
                 * not be turned into a restartable #PF of that instruction-> */
                emulator->dos_pending_page_fault_error = UINT32_MAX;
            }
        }
    }
#endif
    return status;
}

#include "xxemul_x86_fast_dos.inc"

size_t xxemul_x86_format_current(xxemul *emulator, char *buffer, size_t buffer_size)
{
    cdisasm_x86_instruction instruction;

    if (xxemul_x86_decode_current(emulator, &instruction) != XXEMUL_STATUS_OK) {
        if (buffer != NULL && buffer_size > 0u) {
            buffer[0] = '\0';
        }
        return 0u;
    }
    return cdisasm_x86_format_mode(&instruction, xxemul_x86_cdisasm_mode(emulator), CDISASM_FORMAT_SYNTAX_X86_INTEL, buffer, buffer_size);
}
