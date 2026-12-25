/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_LIBRARY_H
#define XXEMUL_INTERNAL_WIN16_LIBRARY_H

#include "xxemul_win16_resources.h"

enum { WIN16_LIBRARY_INIT_GATE = 0xffec };

typedef enum win16_library_state {
    WIN16_LIBRARY_UNINITIALIZED, WIN16_LIBRARY_INITIALIZING,
    WIN16_LIBRARY_INITIALIZED, WIN16_LIBRARY_UNLOADING, WIN16_LIBRARY_FAILED
} win16_library_state;

typedef struct win16_library_export_name {
    struct win16_library_export_name *next;
    uint16_t ordinal;
    char name[256];
} win16_library_export_name;

typedef struct win16_library {
    struct win16_library *next;
    char name[32];
    char path[260];
    unsigned first_slot, segment_count;
    uint16_t data_selector, init_selector, init_ip;
    uint16_t heap_size, heap_start, heap_limit, local_next, next_local_handle;
    uint16_t load_count;
    uint8_t imported;
    win16_library_state state;
    uint32_t *exports;
    win16_library_export_name *export_names;
    win16_resources *resources;
    struct win16_local_block *local_blocks;
} win16_library;

struct xxemul_win16;
xxemul_status win16_ne_map_library(struct xxemul_win16 *process, const uint8_t *image, size_t size, win16_library *library);
void win16_ne_unmap_library(struct xxemul_win16 *process, win16_library *library);
xxemul_status win16_library_call(struct xxemul_win16 *process, const char *module, const char *name,
                                 uint16_t ordinal, int *handled);
uint16_t win16_library_instance(const win16_library *library);
uint32_t win16_library_export(const win16_library *library, const char *name, uint16_t ordinal);
xxemul_status win16_library_load(struct xxemul_win16 *process, const char *name, uint32_t *result, int *pending);
xxemul_status win16_library_free(struct xxemul_win16 *process, uint16_t handle, uint16_t return_selector, int *pending);
xxemul_status win16_library_api_return(struct xxemul_win16 *process, unsigned argument_bytes, uint16_t result);
void win16_destroy_local_blocks(struct win16_local_block **blocks);
xxemul_status win16_library_finish_initialization(struct xxemul_win16 *process);
void win16_link_library_data(struct xxemul_win16 *process);
void win16_libraries_destroy(struct xxemul_win16 *process);

#endif
