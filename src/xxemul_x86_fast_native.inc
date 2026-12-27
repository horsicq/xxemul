/* SPDX-License-Identifier: MIT
 *
 * Flat OS/2 and Darwin guests use the region directly for x86 memory.
 * Their service addresses and any periodic work still belong to step. */

typedef struct xxemul_x86_native_view {
    uint64_t base;
    size_t size;
    uint8_t *data;
} xxemul_x86_native_view;

static XXEMUL_ALWAYS_INLINE uint8_t *xxemul_x86_native_data(const xxemul_x86_native_view *view, uint64_t address, uint8_t size)
{
    const uint64_t offset = address - view->base;
    if (offset > view->size - size) return NULL;
    return view->data + (size_t)offset;
}

#define XXEMUL_FLAT_VIEW xxemul_x86_native_view
#define XXEMUL_FLAT_OTHER xxemul_x86_native_other
#define XXEMUL_FLAT_DATA(emulator, view, address, size, allowed) xxemul_x86_native_data(view, address, size)
#define XXEMUL_FLAT_OTHER_DATA XXEMUL_FLAT_DATA
#include "xxemul_x86_fast_other.inc"
#undef XXEMUL_FLAT_OTHER_DATA

#if XXEMUL_ENABLE_OS2
#define XXEMUL_FLAT_LOOP xxemul_x86_run_os2
#define XXEMUL_FLAT_WIDTH 4u
#define XXEMUL_FLAT_CODE(emulator, ip, low, high) xxemul_os2_fast_code((emulator)->os2, ip, low, high)
#include "xxemul_x86_flat_loop.inc"
#undef XXEMUL_FLAT_CODE
#undef XXEMUL_FLAT_WIDTH
#undef XXEMUL_FLAT_LOOP
#endif

#if XXEMUL_ENABLE_DARWIN
#define XXEMUL_FLAT_LOOP xxemul_x86_run_darwin
#define XXEMUL_FLAT_WIDTH 8u
#define XXEMUL_FLAT_CODE(emulator, ip, low, high) xxemul_darwin_fast_code((emulator)->darwin, ip, low, high)
#include "xxemul_x86_flat_loop.inc"
#undef XXEMUL_FLAT_CODE
#undef XXEMUL_FLAT_WIDTH
#undef XXEMUL_FLAT_LOOP
#endif

#undef XXEMUL_FLAT_DATA
#undef XXEMUL_FLAT_OTHER
#undef XXEMUL_FLAT_VIEW

uint64_t xxemul_x86_run_fast_native(xxemul *emulator, uint64_t limit)
{
    xxemul_x86_native_view view = {emulator->region_address, emulator->region_size, emulator->region_data};
    if (!emulator->x86_decode_cache || emulator->halted || emulator->memory_hook || emulator->step_trace >= 0 ||
        emulator->dos_mode || emulator->x86_segmented || emulator->win16 || emulator->elf_primary ||
        emulator->windows || emulator->linux_process || view.size < 16u ||
        (emulator->x86.flags & (XXEMUL_X86_FLAG_TF | XXEMUL_X86_FLAG_RF)) != 0u) return 0u;
#if XXEMUL_ENABLE_OS2
    if (emulator->os2) {
        uint64_t done;
        if (emulator->mode != XXEMUL_MODE_X86_32) return 0u;
        limit = xxemul_os2_fast_budget(emulator->os2, limit);
        if (limit == 0u) return 0u;
        done = xxemul_x86_run_os2(emulator, &view, limit);
        if (done != 0u) xxemul_os2_fast_commit(emulator->os2, done);
        return done;
    }
#endif
#if XXEMUL_ENABLE_DARWIN
    if (emulator->darwin && emulator->mode == XXEMUL_MODE_X86_64) return xxemul_x86_run_darwin(emulator, &view, limit);
#endif
    return 0u;
}
