/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_RETRO_MEMORY_H
#define XXEMUL_RETRO_MEMORY_H

#include "xxemul_internal.h"
#include <string.h>

/* Instruction bytes wrap inside the current 64 KiB program bank. */
static inline size_t retro_fetch(xxemul *e, uint32_t pc, uint8_t *bytes, size_t limit)
{
    size_t before_wrap = 0x10000u - (pc & 0xffffu);
    size_t n = xxemul_fetch_bytes(e, pc, bytes, limit < before_wrap ? limit : before_wrap);
    if (n == before_wrap && n < limit)
        n += xxemul_fetch_bytes(e, pc & 0xff0000u, bytes + n, limit - n);
    return n;
}

static inline xxemul_status retro_decode_error(xxemul *e, uint32_t pc, size_t n, cdisasm_status status)
{
    if (!n || status == CDISASM_STATUS_TRUNCATED) {
        if (e->in_step) {
            e->fault_address = (pc & 0xff0000u) | (uint16_t)(pc + n);
            e->fault_access = 8;
            e->fault_address_valid = 1;
        }
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_DECODE_ERROR;
}

/* Data accesses are either one byte or a separately addressed pair. Check
 * both sides of noncontiguous writes before publishing either byte. */
static inline xxemul_status retro_access(xxemul *e, uint32_t addr, uint32_t next,
                                         uint8_t *bytes, unsigned size, int write)
{
    xxemul_status status;
    if (size == 2 && next != addr + 1) {
        if (write && (next < e->region_address || next - e->region_address >= e->region_size))
            return xxemul_write_memory(e, next, bytes + 1, 1);
        status = retro_access(e, addr, 0, bytes, 1, write);
        if (status != XXEMUL_STATUS_OK) return status;
        return retro_access(e, next, 0, bytes + 1, 1, write);
    }
    status = write ? xxemul_write_memory(e, addr, bytes, size)
                   : xxemul_read_memory(e, addr, bytes, size);
    if (status == XXEMUL_STATUS_OK && e->in_step && e->memory_hook)
        e->memory_hook(e->memory_hook_context, addr, size, write);
    return status;
}

static inline size_t retro_format_text(const char *text, size_t length, char *out, size_t size)
{
    if (out && size) {
        size_t n = length < size - 1 ? length : size - 1;
        memcpy(out, text, n);
        out[n] = '\0';
    }
    return length;
}
#endif
