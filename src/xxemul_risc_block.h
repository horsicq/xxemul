/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_RISC_BLOCK_H
#define XXEMUL_RISC_BLOCK_H

/* The architecture is fixed at creation. Use the same host-only cache slot
 * as ARM so that the layout of saved machine state stays the same. */
static inline void *xxemul_risc_blocks(xxemul *emulator, size_t size)
{
    if (emulator->x86_decode_cache == NULL)
        emulator->x86_decode_cache = (xxemul_x86_decode_cache_entry *)xx_mem_calloc(1u, size);
    return emulator->x86_decode_cache;
}

/* Compare host addresses so that aliases of guest code are also detected. */
static inline int xxemul_risc_block_written(const uint8_t *code, unsigned length,
                                            const uint8_t *data, unsigned size)
{
    return (uintptr_t)data - (uintptr_t)code < length ||
           (uintptr_t)code - (uintptr_t)data < size;
}

#endif
