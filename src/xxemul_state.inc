/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Machine save-state: xxemul_save_state / xxemul_load_state. Included by xxemul.c.
 *
 * File format, version 1 (every integer little-endian):
 *
 *   header
 *     char[8]  "XXEMULST"
 *     u32      format_version (1)
 *     u32      header_size (bytes from the magic to the first chunk)
 *     u32      arch, mode, cpu_id
 *     u32      backend (0 self-contained: DOS, CP/M, bare CPU; 2 Linux/FreeBSD
 *              process; the other OS personalities are not saved yet)
 *     u64      region_address, region_size
 *     u32      CORE size, sizeof(void *), layout id, flags (0)
 *   chunks, each: char[4] tag, u32 zero, u64 payload size, payload
 *     "CORE"   struct xxemul prefix, host-owned fields zeroed (see the list below)
 *     "RAM "   u32 page size, u64 page count, a bitmap with one bit per page
 *              (1 = stored), then the stored pages; absent pages are all zero
 *     "VGAP"   EGA/VGA planar video memory, when the machine has it
 *     "DOSS"   the MS-DOS process session (xxemul_dos_files_state.inc)
 *     "LNX "   the Linux/FreeBSD process, with a backend 2 header
 *              (platforms/linux/xxemul_linux_state.inc)
 *     "XTRA"   an opaque blob of the caller (frontend / CP/M machine state)
 *     "END "   u64 FNV-1a of every byte before this chunk
 *
 * The CORE blob and the DOS session are raw structures, so a state file belongs
 * to one build layout: the header carries the CORE size, the pointer size
 * and XXEMUL_STATE_LAYOUT, and a load refuses any mismatch. Bump
 * XXEMUL_STATE_LAYOUT whenever a serialized structure changes without changing
 * its size.
 *
 * Host files are not part of a state: open files, mounted images and floppies
 * are re-attached by path, and their content is whatever is on disk at load.
 * (A Linux/FreeBSD descriptor is the exception: that file model holds the whole
 * file in memory between open and close, so the content is in "LNX ".) */

#include "xxemul_state.h"
#include "xxemul_state_avx.inc"

/* The former last field ended on the machine's alignment boundary. */
_Static_assert(XXEMUL_STATE_CORE_SIZE == offsetof(xxemul, image_stack_room) + sizeof(uint64_t) &&
               XXEMUL_STATE_CORE_SIZE % _Alignof(xxemul) == 0u, "Keep the original CORE size including tail padding");

#define XXEMUL_STATE_MAGIC "XXEMULST"
#define XXEMUL_STATE_FORMAT_VERSION UINT32_C(1)
#define XXEMUL_STATE_LAYOUT UINT32_C(2)
#define XXEMUL_STATE_LAYOUT_NO_YMM UINT32_C(1) /* the same structures without the YMM upper halves */
#define XXEMUL_STATE_PAGE UINT32_C(4096)
#define XXEMUL_STATE_HEADER_SIZE 64u
#define XXEMUL_STATE_CHUNK_HEADER 16u

/* Host-owned fields of struct xxemul: pointers into live allocations, callbacks
 * with their contexts, and debugger/frontend switches. A save writes them as
 * zeros; a load keeps the live emulator's values and never takes them from the
 * file. Everything else in the structure is plain machine state and is restored
 * verbatim. Keep this list exhaustive: a pointer missing here would be restored
 * from the file as a dangling address.
 *
 *   x86_decode_cache            architecture's rebuildable decode cache; dropped
 *                               on load and reallocated lazily
 *   m68k_fast_cache             the same for the fast loop of the 68000
 *   region_data                 guest RAM buffer; its content is the "RAM " chunk
 *   amigaos, windows, darwin,   OS personality object graphs (the backend); a
 *   os2, win16                  state is only saved and loaded when all are NULL
 *   linux_process               Linux/FreeBSD process; its content is "LNX " and
 *                               is restored into the live object
 *   pending_windows_images,     heap path strings of images requested before the
 *   pending_windows_image_count Windows process exists
 *   dos_floppy                  open raw floppy images; re-attached by path by
 *                               the DOS session serializer
 *   vga_planar                  planar video memory; its content is "VGAP"
 *   output_callback/context,    frontend console callbacks
 *   stream_output/context
 *   console_file/context        frontend access to redirected files
 *   memory_hook/context         debugger memory hook
 *   memory_metrics              live counters outside the serialized prefix
 *   m68k_trap_hook/context      platform trap hook (Atari ST, AmigaOS)
 *   audio                       host PCM output queue of the PC speaker
 *   m68k_labels                 debug labels derived from the input image
 *   elf_primary, elf_names,     ELF loader graph and symbol-name table, derived
 *   elf_images, linux_root
 *                               from the image; the loader's run cursor is in "LNX "
 *   pending_windows_drives      folders requested before the Windows process exists
 *   dos_ems, dos_xms            expanded/extended memory; their content is "EMS "
 *                               and "XMS ", and a load builds new ones
 *   dos_printer_file, net       host file of the printer, loopback sockets
 *   console_mode                how this run feeds the guest's keyboard
 *   debug_traps, step_trace     debugger / diagnostic switches of this process */
#if XXEMUL_ENABLE_M68K
#define XXEMUL_STATE_M68K_FIELDS(X) X(m68k_fast_cache)
#else
#define XXEMUL_STATE_M68K_FIELDS(X)
#endif
#define XXEMUL_STATE_HOST_FIELDS(X) \
    XXEMUL_STATE_M68K_FIELDS(X) \
    X(x86_decode_cache) \
    X(region_data) \
    X(dos_clock_step) \
    X(dos_clock_step_protected) \
    X(m68k_labels) \
    X(amigaos) \
    X(atari) \
    X(windows) \
    X(linux_process) \
    X(darwin) \
    X(os2) \
    X(win16) \
    X(pending_windows_images) \
    X(pending_windows_image_count) \
    X(dos_floppy) \
    X(vga_planar) \
    X(output_callback) \
    X(output_context) \
    X(stream_output) \
    X(stream_output_context) \
    X(console_file) \
    X(console_file_context) \
    X(memory_hook) \
    X(memory_hook_context) \
    X(memory_metrics) \
    X(m68k_trap_hook) \
    X(m68k_trap_context) \
    X(audio) \
    X(elf_primary) \
    X(elf_names) \
    X(elf_images) \
    X(linux_root) \
    X(pending_windows_drives) \
    X(dos_ems) \
    X(dos_xms) \
    X(dos_printer_file) \
    X(net) \
    X(debug_traps) \
    X(console_mode) \
    X(step_trace)

#define XXEMUL_STATE_CLEAR_FIELD(field) memset(&target->field, 0, sizeof(target->field));
#define XXEMUL_STATE_COPY_FIELD(field) memcpy(&target->field, &source->field, sizeof(target->field));

void xxemul_state_clear_host_fields(xxemul *target)
{
    XXEMUL_STATE_HOST_FIELDS(XXEMUL_STATE_CLEAR_FIELD)
}

void xxemul_state_copy_host_fields(xxemul *target, const xxemul *source)
{
    XXEMUL_STATE_HOST_FIELDS(XXEMUL_STATE_COPY_FIELD)
}

/* Padding of the raw CORE blob: see XXEMUL_STATE_SCRUB_BEGIN. These are the
 * members assigned as whole structures from stack temporaries. */
void xxemul_state_scrub(xxemul *copy)
{
    size_t index;
    xxemul_state_scrub_x86(&copy->x86);
    xxemul_state_scrub_segments(copy->dos_segments, 6u);
    for (index = 0u; index < XXEMUL_DPMI_TRANSITIONS; ++index) {
        XXEMUL_STATE_SCRUB_BEGIN(xxemul_dpmi_transition, &copy->dos_dpmi_transitions[index])
        XXEMUL_STATE_SCRUB_FIELD(state)
        XXEMUL_STATE_SCRUB_FIELD(segments)
        XXEMUL_STATE_SCRUB_FIELD(mode)
        XXEMUL_STATE_SCRUB_FIELD(cr0)
        XXEMUL_STATE_SCRUB_FIELD(packet_offset)
        XXEMUL_STATE_SCRUB_FIELD(packet_selector)
        XXEMUL_STATE_SCRUB_FIELD(real_ss)
        XXEMUL_STATE_SCRUB_FIELD(real_sp)
        XXEMUL_STATE_SCRUB_FIELD(kind)
        XXEMUL_STATE_SCRUB_FIELD(callback)
        XXEMUL_STATE_SCRUB_FIELD(resume_host)
        XXEMUL_STATE_SCRUB_FIELD(vector)
        XXEMUL_STATE_SCRUB_FIELD(real_port92)
        XXEMUL_STATE_SCRUB_FIELD(real_kbc)
        XXEMUL_STATE_SCRUB_END();
        xxemul_state_scrub_x86(&copy->dos_dpmi_transitions[index].state);
        xxemul_state_scrub_segments(copy->dos_dpmi_transitions[index].segments, 6u);
    }
    for (index = 0u; index < XXEMUL_DPMI_CALLBACK_SLOTS; ++index) {
        XXEMUL_STATE_SCRUB_BEGIN(xxemul_dpmi_callback, &copy->dos_dpmi_callbacks[index])
        XXEMUL_STATE_SCRUB_FIELD(procedure_offset)
        XXEMUL_STATE_SCRUB_FIELD(packet_offset)
        XXEMUL_STATE_SCRUB_FIELD(procedure_selector)
        XXEMUL_STATE_SCRUB_FIELD(packet_selector)
        XXEMUL_STATE_SCRUB_FIELD(stack_alias)
        XXEMUL_STATE_SCRUB_FIELD(active)
        XXEMUL_STATE_SCRUB_END();
    }
    XXEMUL_STATE_SCRUB_BEGIN(xxemul_machine_profile, &copy->machine_profile)
    XXEMUL_STATE_SCRUB_FIELD(video_adapter)
    XXEMUL_STATE_SCRUB_FIELD(conventional_kib)
    XXEMUL_STATE_SCRUB_FIELD(extended_kib)
    XXEMUL_STATE_SCRUB_FIELD(fixed_disk_count)
    XXEMUL_STATE_SCRUB_FIELD(fixed_disk_mib)
    XXEMUL_STATE_SCRUB_END();
    XXEMUL_STATE_SCRUB_BEGIN(xxemul_volume, &copy->volume)
    XXEMUL_STATE_SCRUB_FIELD(serial)
    XXEMUL_STATE_SCRUB_FIELD(label)
    XXEMUL_STATE_SCRUB_FIELD(filesystem)
    XXEMUL_STATE_SCRUB_FIELD(total_bytes)
    XXEMUL_STATE_SCRUB_FIELD(free_bytes)
    XXEMUL_STATE_SCRUB_END();
}

enum {
    XXEMUL_STATE_BACKEND_NONE = 0,
    XXEMUL_STATE_BACKEND_WINDOWS,
    XXEMUL_STATE_BACKEND_LINUX,
    XXEMUL_STATE_BACKEND_DARWIN,
    XXEMUL_STATE_BACKEND_OS2,
    XXEMUL_STATE_BACKEND_WIN16,
    XXEMUL_STATE_BACKEND_AMIGAOS,
    XXEMUL_STATE_BACKEND_ELF,
    XXEMUL_STATE_BACKEND_ATARIST
};

void xxemul_state_normalize_x87(xxemul *emulator)
{
    xxemul_x87_check_env_layout(emulator);
    emulator->x87_status = xxemul_x87_summarize(emulator->x87_status, emulator->x87_control);
}

static uint32_t xxemul_state_backend(const xxemul *emulator)
{
    if (emulator->windows) return XXEMUL_STATE_BACKEND_WINDOWS;
    if (emulator->linux_process) return XXEMUL_STATE_BACKEND_LINUX;
    if (emulator->darwin) return XXEMUL_STATE_BACKEND_DARWIN;
    if (emulator->os2) return XXEMUL_STATE_BACKEND_OS2;
    if (emulator->win16) return XXEMUL_STATE_BACKEND_WIN16;
    if (emulator->amigaos) return XXEMUL_STATE_BACKEND_AMIGAOS;
    if (emulator->atari) return XXEMUL_STATE_BACKEND_ATARIST;
    if (emulator->elf_primary) return XXEMUL_STATE_BACKEND_ELF;
    return XXEMUL_STATE_BACKEND_NONE;
}

static const char *xxemul_state_backend_name(uint32_t backend)
{
    switch (backend) {
        case XXEMUL_STATE_BACKEND_NONE: return "self-contained";
        case XXEMUL_STATE_BACKEND_WINDOWS: return "Windows";
        case XXEMUL_STATE_BACKEND_ATARIST: return "Atari ST";
        case XXEMUL_STATE_BACKEND_LINUX: return "Linux/FreeBSD";
        case XXEMUL_STATE_BACKEND_DARWIN: return "Darwin";
        case XXEMUL_STATE_BACKEND_OS2: return "OS/2";
        case XXEMUL_STATE_BACKEND_WIN16: return "16-bit Windows";
        case XXEMUL_STATE_BACKEND_AMIGAOS: return "AmigaOS";
        case XXEMUL_STATE_BACKEND_ELF: return "ELF loader";
        default: return "unknown";
    }
}

/* Backends a state can hold. */
static int xxemul_state_backend_supported(uint32_t backend)
{
    return backend == XXEMUL_STATE_BACKEND_NONE || (XXEMUL_ENABLE_WINDOWS && backend == XXEMUL_STATE_BACKEND_WINDOWS) ||
           (XXEMUL_ENABLE_ELF && backend == XXEMUL_STATE_BACKEND_LINUX);
}

static uint32_t xxemul_state_mode_family(uint32_t mode)
{
    if (mode == XXEMUL_MODE_X86_32) return XXEMUL_MODE_X86_16;
    if (mode == XXEMUL_MODE_ARM_T32) return XXEMUL_MODE_ARM_A32;
    return mode;
}

static uint64_t xxemul_state_hash(const uint8_t *bytes, size_t size)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    size_t index;
    for (index = 0u; index < size; ++index) {
        hash ^= bytes[index];
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

/* Starts a chunk and returns the offset of its size field, patched by _end. */
static size_t xxemul_state_chunk_begin(xxemul_state_buffer *out, const char tag[4])
{
    size_t size_offset;
    xxemul_state_put(out, tag, 4u);
    xxemul_state_put_u32(out, 0u);
    size_offset = out->size;
    xxemul_state_put_u64(out, 0u);
    return size_offset;
}

static void xxemul_state_chunk_end(xxemul_state_buffer *out, size_t size_offset)
{
    uint64_t size;
    unsigned index;
    if (out->failed) return;
    size = (uint64_t)(out->size - size_offset - 8u);
    for (index = 0u; index < 8u; ++index) out->data[size_offset + index] = (uint8_t)(size >> (index * 8u));
}

static int xxemul_state_page_stored(const uint8_t *page, size_t size)
{
    size_t index;
    for (index = 0u; index < size; ++index)
        if (page[index]) return 1;
    return 0;
}

/* A block of guest memory: a bitmap of its pages, then the ones that are not all zero. */
void xxemul_state_put_memory(xxemul_state_buffer *out, const uint8_t *data, size_t total)
{
    const size_t page = XXEMUL_STATE_PAGE;
    size_t pages = total / page + (total % page != 0u);
    size_t bitmap_size = (pages + 7u) / 8u;
    size_t bitmap_offset, index;
    xxemul_state_put_u32(out, XXEMUL_STATE_PAGE);
    xxemul_state_put_u64(out, (uint64_t)pages);
    bitmap_offset = out->size;
    if (!xxemul_state_reserve(out, bitmap_size)) return;
    memset(out->data + bitmap_offset, 0, bitmap_size);
    for (index = 0u; index < pages; ++index) {
        size_t offset = index * page;
        size_t size = total - offset < page ? total - offset : page;
        if (!xxemul_state_page_stored(data + offset, size)) continue;
        xxemul_state_put(out, data + offset, size);
        if (out->failed) return;
        out->data[bitmap_offset + index / 8u] |= (uint8_t)(1u << (index % 8u));
    }
}

/* Checks a "RAM " payload against the region; with `target` also expands it. */
int xxemul_state_get_ram(const uint8_t *payload, size_t payload_size, size_t region_size, uint8_t *target)
{
    xxemul_state_cursor cursor = {payload, payload_size, 0u, 0};
    const size_t page = XXEMUL_STATE_PAGE;
    size_t pages = region_size / page + (region_size % page != 0u);
    uint32_t stored_page = xxemul_state_get_u32(&cursor);
    uint64_t stored_pages = xxemul_state_get_u64(&cursor);
    const uint8_t *bitmap;
    size_t index;
    if (cursor.failed || stored_page != XXEMUL_STATE_PAGE || stored_pages != (uint64_t)pages) return 0;
    bitmap = xxemul_state_take(&cursor, (pages + 7u) / 8u);
    if (!bitmap && pages) return 0;
    for (index = 0u; index < pages; ++index) {
        size_t offset = index * page;
        size_t size = region_size - offset < page ? region_size - offset : page;
        if (bitmap[index / 8u] & (1u << (index % 8u))) {
            const uint8_t *bytes = xxemul_state_take(&cursor, size);
            if (!bytes) return 0;
            if (target) memcpy(target + offset, bytes, size);
        } else if (target) {
            memset(target + offset, 0, size);
        }
    }
    return cursor.offset == cursor.size;
}

static void xxemul_state_put_ems(xxemul_state_buffer *out, const xxemul_dos_ems *ems)
{
    size_t index;
    xxemul_state_put_u32(out, ems->frame_seg);
    for (index = 0u; index < 4u; ++index) xxemul_state_put_u32(out, (uint32_t)ems->phys_page[index]);
    for (index = 0u; index < 4u; ++index) xxemul_state_put_u32(out, (uint32_t)ems->saved_phys[index]);
    xxemul_state_put(out, ems->page_owner, sizeof(ems->page_owner));
    for (index = 0u; index < XXEMUL_EMS_HANDLES; ++index) {
        xxemul_state_put_u32(out, ems->handle[index].used);
        xxemul_state_put_u32(out, ems->handle[index].base);
        xxemul_state_put_u32(out, ems->handle[index].count);
    }
    xxemul_state_put_memory(out, ems->mem, (size_t)XXEMUL_EMS_TOTAL_PAGES * XXEMUL_EMS_PAGE_SIZE);
}

static void xxemul_state_free_ems(xxemul_dos_ems *ems)
{
    if (ems) free(ems->mem);
    free(ems);
}

/* NULL with *status set when the section is malformed or memory runs out. */
static xxemul_dos_ems *xxemul_state_get_ems(const uint8_t *data, size_t size, size_t region_size, xxemul_status *status)
{
    const size_t total = (size_t)XXEMUL_EMS_TOTAL_PAGES * XXEMUL_EMS_PAGE_SIZE;
    xxemul_state_cursor cursor = {data, size, 0u, 0};
    xxemul_dos_ems *ems = (xxemul_dos_ems *)calloc(1u, sizeof(*ems));
    const uint8_t *owners;
    uint32_t frame;
    size_t index;
    int valid;
    *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!ems || !(ems->mem = (uint8_t *)malloc(total))) goto fail;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    frame = xxemul_state_get_u32(&cursor);
    valid = frame <= 0xffffu && (size_t)frame * 16u + 4u * (size_t)XXEMUL_EMS_PAGE_SIZE <= region_size;
    ems->frame_seg = (uint16_t)frame;
    for (index = 0u; index < 8u; ++index) {
        int32_t page = (int32_t)xxemul_state_get_u32(&cursor);
        if (page < -1 || page >= (int32_t)XXEMUL_EMS_TOTAL_PAGES) valid = 0;
        if (index < 4u) ems->phys_page[index] = page;
        else ems->saved_phys[index - 4u] = page;
    }
    owners = xxemul_state_take(&cursor, sizeof(ems->page_owner));
    if (!owners) goto fail;
    memcpy(ems->page_owner, owners, sizeof(ems->page_owner));
    for (index = 0u; index < XXEMUL_EMS_HANDLES; ++index) {
        uint32_t used = xxemul_state_get_u32(&cursor), base = xxemul_state_get_u32(&cursor), count = xxemul_state_get_u32(&cursor);
        if (used > 1u || base > XXEMUL_EMS_TOTAL_PAGES || count > XXEMUL_EMS_TOTAL_PAGES || base + count > XXEMUL_EMS_TOTAL_PAGES) valid = 0;
        ems->handle[index].used = (uint8_t)used;
        ems->handle[index].base = (uint16_t)base;
        ems->handle[index].count = (uint16_t)count;
    }
    if (valid && !cursor.failed && xxemul_state_get_ram(data + cursor.offset, size - cursor.offset, total, ems->mem)) {
        *status = XXEMUL_STATUS_OK;
        return ems;
    }
fail:
    xxemul_state_free_ems(ems);
    return NULL;
}

static void xxemul_state_put_xms(xxemul_state_buffer *out, const xxemul_dos_xms *xms)
{
    size_t index;
    xxemul_state_put_u32(out, xms->a20);
    xxemul_state_put_u32(out, xms->hma_allocated);
    for (index = 0u; index < XXEMUL_XMS_HANDLES; ++index) {
        size_t size_offset;
        uint64_t size;
        unsigned byte;
        xxemul_state_put_u32(out, xms->handle[index].used);
        if (!xms->handle[index].used) continue;
        xxemul_state_put_u32(out, xms->handle[index].lock);
        xxemul_state_put_u32(out, xms->handle[index].size_kb);
        size_offset = out->size;
        xxemul_state_put_u64(out, 0u);
        xxemul_state_put_memory(out, xms->handle[index].mem, (size_t)xms->handle[index].size_kb * 1024u);
        if (out->failed) return;
        size = (uint64_t)(out->size - size_offset - 8u);
        for (byte = 0u; byte < 8u; ++byte) out->data[size_offset + byte] = (uint8_t)(size >> (byte * 8u));
    }
}

static void xxemul_state_free_xms(xxemul_dos_xms *xms)
{
    size_t index;
    for (index = 0u; xms && index < XXEMUL_XMS_HANDLES; ++index) free(xms->handle[index].mem);
    free(xms);
}

static xxemul_dos_xms *xxemul_state_get_xms(const uint8_t *data, size_t size, xxemul_status *status)
{
    xxemul_state_cursor cursor = {data, size, 0u, 0};
    xxemul_dos_xms *xms = (xxemul_dos_xms *)calloc(1u, sizeof(*xms));
    uint32_t total = 0u;
    size_t index;
    *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!xms) return NULL;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    xms->a20 = (uint8_t)(xxemul_state_get_u32(&cursor) != 0u);
    xms->hma_allocated = (uint8_t)(xxemul_state_get_u32(&cursor) != 0u);
    for (index = 0u; index < XXEMUL_XMS_HANDLES; ++index) {
        uint32_t used = xxemul_state_get_u32(&cursor), lock, kib;
        uint64_t stored;
        const uint8_t *memory;
        if (!used) continue;
        lock = xxemul_state_get_u32(&cursor);
        kib = xxemul_state_get_u32(&cursor);
        stored = xxemul_state_get_u64(&cursor);
        if (cursor.failed || used != 1u || lock > 0xffffu || !kib || kib > 0x10000u - total || stored > (uint64_t)(cursor.size - cursor.offset)) goto fail;
        total += kib;
        memory = xxemul_state_take(&cursor, (size_t)stored);
        xms->handle[index].mem = (uint8_t *)malloc((size_t)kib * 1024u);
        if (!xms->handle[index].mem) {
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
            goto fail;
        }
        if (!memory || !xxemul_state_get_ram(memory, (size_t)stored, (size_t)kib * 1024u, xms->handle[index].mem)) goto fail;
        xms->handle[index].used = 1u;
        xms->handle[index].lock = (uint16_t)lock;
        xms->handle[index].size_kb = kib;
    }
    if (!cursor.failed && cursor.offset == cursor.size) {
        *status = XXEMUL_STATUS_OK;
        return xms;
    }
fail:
    xxemul_state_free_xms(xms);
    return NULL;
}

static xxemul_status xxemul_state_write_file(const char *path, const xxemul_state_buffer *buffer)
{
    xx_io_device *file = xx_io_file_open(path, "wb");
    size_t written = 0u;
    int failed = 0;
    if (!file) return XXEMUL_STATUS_IO_ERROR;
    while (written < buffer->size) {
        size_t part = buffer->size - written < ((size_t)1u << 24u) ? buffer->size - written : ((size_t)1u << 24u);
        if (xx_io_write(file, buffer->data + written, part) != (ssize_t)part) {
            failed = 1;
            break;
        }
        written += part;
    }
    if (xx_io_close(file) != 0) failed = 1;
    return failed ? XXEMUL_STATUS_IO_ERROR : XXEMUL_STATUS_OK;
}

static xxemul_status xxemul_state_read_file(const char *path, uint8_t **data, size_t *size)
{
    xx_io_device *file = xx_io_file_open(path, "rb");
    int64_t total;
    uint8_t *bytes;
    size_t done = 0u;
    *data = NULL;
    *size = 0u;
    if (!file) return XXEMUL_STATUS_IO_ERROR;
    total = xx_io_total_size(file);
    if (total < 0 || (uint64_t)total > (uint64_t)(SIZE_MAX / 2u)) {
        xx_io_close(file);
        return XXEMUL_STATUS_IO_ERROR;
    }
    bytes = (uint8_t *)malloc(total ? (size_t)total : 1u);
    if (!bytes) {
        xx_io_close(file);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    while (done < (size_t)total) {
        size_t part = (size_t)total - done < ((size_t)1u << 24u) ? (size_t)total - done : ((size_t)1u << 24u);
        ssize_t got = xx_io_read(file, bytes + done, part);
        if (got <= 0) break;
        done += (size_t)got;
    }
    xx_io_close(file);
    if (done != (size_t)total) {
        free(bytes);
        return XXEMUL_STATUS_IO_ERROR;
    }
    *data = bytes;
    *size = done;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_save_state_ex(xxemul *emulator, const char *path, const void *extra, size_t extra_size,
                                   char *error, size_t error_size)
{
    xxemul_state_buffer out = {0};
    xxemul_status status = XXEMUL_STATUS_OK;
    uint32_t backend;
    size_t chunk;

    if (error && error_size) error[0] = '\0';
    if (!emulator || !path || !path[0] || (extra_size && !extra)) {
        xxemul_state_message(error, error_size, "Invalid save-state arguments");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (emulator->in_step) {
        xxemul_state_message(error, error_size, "A machine state cannot be saved during an instruction step");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    backend = xxemul_state_backend(emulator);
    if (!xxemul_state_backend_supported(backend)) {
        xxemul_state_message(error, error_size, "Save state is not supported for the %s backend yet",
                             xxemul_state_backend_name(backend));
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }

    xxemul_state_put(&out, XXEMUL_STATE_MAGIC, 8u);
    xxemul_state_put_u32(&out, XXEMUL_STATE_FORMAT_VERSION);
    xxemul_state_put_u32(&out, XXEMUL_STATE_HEADER_SIZE);
    xxemul_state_put_u32(&out, (uint32_t)emulator->arch);
    xxemul_state_put_u32(&out, (uint32_t)emulator->mode);
    xxemul_state_put_u32(&out, (uint32_t)emulator->cpu_id);
    xxemul_state_put_u32(&out, backend);
    xxemul_state_put_u64(&out, emulator->region_address);
    xxemul_state_put_u64(&out, (uint64_t)emulator->region_size);
    xxemul_state_put_u32(&out, (uint32_t)XXEMUL_STATE_CORE_SIZE);
    xxemul_state_put_u32(&out, (uint32_t)sizeof(void *));
    xxemul_state_put_u32(&out, XXEMUL_STATE_LAYOUT);
    xxemul_state_put_u32(&out, 0u);

    chunk = xxemul_state_chunk_begin(&out, "CORE");
    {
        size_t offset = out.size;
        if (xxemul_state_reserve(&out, XXEMUL_STATE_CORE_SIZE)) {
            /* Copy to an aligned temporary so the field accesses stay well-defined. */
            xxemul *copy = (xxemul *)malloc(sizeof(*copy));
            if (!copy) out.failed = 1;
            else {
                memcpy(copy, emulator, sizeof(*copy));
                xxemul_state_clear_host_fields(copy);
                xxemul_state_scrub(copy);
                memcpy(out.data + offset, copy, XXEMUL_STATE_CORE_SIZE);
                free(copy);
            }
        }
    }
    xxemul_state_chunk_end(&out, chunk);

    chunk = xxemul_state_chunk_begin(&out, "RAM ");
    xxemul_state_put_memory(&out, emulator->region_data, emulator->region_size);
    xxemul_state_chunk_end(&out, chunk);

    if (emulator->vga_planar) {
        chunk = xxemul_state_chunk_begin(&out, "VGAP");
        xxemul_state_put(&out, emulator->vga_planar, xxemul_vga_planar_state_size());
        xxemul_state_chunk_end(&out, chunk);
    }
    if (emulator->dos_ems && emulator->dos_ems->mem) {
        chunk = xxemul_state_chunk_begin(&out, "EMS ");
        xxemul_state_put_ems(&out, emulator->dos_ems);
        xxemul_state_chunk_end(&out, chunk);
    }
    if (emulator->dos_xms) {
        chunk = xxemul_state_chunk_begin(&out, "XMS ");
        xxemul_state_put_xms(&out, emulator->dos_xms);
        xxemul_state_chunk_end(&out, chunk);
    }
#if XXEMUL_ENABLE_MSDOS
    if (emulator->dos_mode && xxemul_dos_files_state_present(emulator)) {
        chunk = xxemul_state_chunk_begin(&out, "DOSS");
        status = xxemul_dos_files_state_save(emulator, &out, error, error_size);
        xxemul_state_chunk_end(&out, chunk);
    }
#endif
#if XXEMUL_ENABLE_ELF
    if (status == XXEMUL_STATUS_OK && backend == XXEMUL_STATE_BACKEND_LINUX) {
        chunk = xxemul_state_chunk_begin(&out, "LNX ");
        status = xxemul_linux_state_save(emulator, &out, error, error_size);
        xxemul_state_chunk_end(&out, chunk);
    }
#endif
#if XXEMUL_ENABLE_WINDOWS
    if (status == XXEMUL_STATUS_OK && backend == XXEMUL_STATE_BACKEND_WINDOWS) {
        chunk = xxemul_state_chunk_begin(&out, "WIN ");
        status = xxemul_windows_state_save(emulator, &out, error, error_size);
        xxemul_state_chunk_end(&out, chunk);
    }
#endif
    if (status == XXEMUL_STATUS_OK && extra_size) {
        chunk = xxemul_state_chunk_begin(&out, "XTRA");
        xxemul_state_put(&out, extra, extra_size);
        xxemul_state_chunk_end(&out, chunk);
    }
    if (status == XXEMUL_STATUS_OK && !out.failed) {
        uint64_t hash = xxemul_state_hash(out.data, out.size);
        chunk = xxemul_state_chunk_begin(&out, "END ");
        xxemul_state_put_u64(&out, hash);
        xxemul_state_chunk_end(&out, chunk);
    }
    if (status == XXEMUL_STATUS_OK && out.failed) {
        status = XXEMUL_STATUS_OUT_OF_MEMORY;
        xxemul_state_message(error, error_size, "Out of memory while saving the machine state");
    }
    if (status == XXEMUL_STATUS_OK) {
        status = xxemul_state_write_file(path, &out);
        if (status != XXEMUL_STATUS_OK) xxemul_state_message(error, error_size, "Cannot write the state file '%s'", path);
    }
    xxemul_state_buffer_free(&out);
    return status;
}

xxemul_status xxemul_save_state(xxemul *emulator, const char *path)
{
    return xxemul_save_state_ex(emulator, path, NULL, 0u, NULL, 0u);
}

typedef struct xxemul_state_chunk {
    const uint8_t *data;
    size_t size;
    int present;
} xxemul_state_chunk;

xxemul_status xxemul_load_state_ex(xxemul *emulator, const char *path, xxemul_state_extra_callback accept_extra,
                                   void *extra_context, char *error, size_t error_size)
{
    uint8_t *file = NULL;
    size_t file_size = 0u;
    xxemul_state_cursor cursor;
    xxemul_state_chunk core = {0}, ram = {0}, vga = {0}, ems = {0}, xms = {0}, dos = {0}, lnx = {0}, win = {0}, extra = {0};
    xxemul_status status;
    xxemul *shadow = NULL;
    xxemul_vga_planar *new_vga = NULL;
    xxemul_dos_ems *new_ems = NULL;
    xxemul_dos_xms *new_xms = NULL;
    void *dos_prepared = NULL;
    void *linux_prepared = NULL;
    void *windows_prepared = NULL;
    uint32_t live_backend;
    uint32_t version, header_size, arch, mode, cpu_id, backend, struct_size, pointer_size, layout;
    uint64_t region_address, region_size;
    int ended = 0;
    (void)dos_prepared;
    (void)linux_prepared;
    (void)windows_prepared;

    if (error && error_size) error[0] = '\0';
    if (!emulator || !path || !path[0]) {
        xxemul_state_message(error, error_size, "Invalid load-state arguments");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (emulator->in_step) {
        xxemul_state_message(error, error_size, "A machine state cannot be loaded during an instruction step");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    live_backend = xxemul_state_backend(emulator);
    if (!xxemul_state_backend_supported(live_backend)) {
        xxemul_state_message(error, error_size, "Load state is not supported for the %s backend yet",
                             xxemul_state_backend_name(live_backend));
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    status = xxemul_state_read_file(path, &file, &file_size);
    if (status != XXEMUL_STATUS_OK) {
        xxemul_state_message(error, error_size, "Cannot read the state file '%s'", path);
        return status;
    }

    /* 1. Header: the file must describe this very machine. */
    cursor.data = file;
    cursor.size = file_size;
    cursor.offset = 0u;
    cursor.failed = 0;
    {
        const uint8_t *magic = xxemul_state_take(&cursor, 8u);
        if (!magic || memcmp(magic, XXEMUL_STATE_MAGIC, 8u) != 0) {
            xxemul_state_message(error, error_size, "'%s' is not an xxemul state file", path);
            status = XXEMUL_STATUS_INVALID_IMAGE;
            goto done;
        }
    }
    version = xxemul_state_get_u32(&cursor);
    header_size = xxemul_state_get_u32(&cursor);
    arch = xxemul_state_get_u32(&cursor);
    mode = xxemul_state_get_u32(&cursor);
    cpu_id = xxemul_state_get_u32(&cursor);
    backend = xxemul_state_get_u32(&cursor);
    region_address = xxemul_state_get_u64(&cursor);
    region_size = xxemul_state_get_u64(&cursor);
    struct_size = xxemul_state_get_u32(&cursor);
    pointer_size = xxemul_state_get_u32(&cursor);
    layout = xxemul_state_get_u32(&cursor);
    (void)xxemul_state_get_u32(&cursor);
    if (cursor.failed) {
        xxemul_state_message(error, error_size, "The state file is truncated");
        status = XXEMUL_STATUS_INVALID_IMAGE;
        goto done;
    }
    status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (version != XXEMUL_STATE_FORMAT_VERSION || header_size != XXEMUL_STATE_HEADER_SIZE) {
        xxemul_state_message(error, error_size, "Unsupported state file version %u (this build reads version %u)",
                             (unsigned)version, (unsigned)XXEMUL_STATE_FORMAT_VERSION);
        goto done;
    }
    if (!xxemul_state_backend_supported(backend)) {
        xxemul_state_message(error, error_size, "The state file holds a %s machine, which cannot be loaded yet",
                             xxemul_state_backend_name(backend));
        goto done;
    }
    if (backend != live_backend) {
        xxemul_state_message(error, error_size, "The state file holds a %s machine; this one is a %s machine",
                             xxemul_state_backend_name(backend), xxemul_state_backend_name(live_backend));
        goto done;
    }
    if (pointer_size != (uint32_t)sizeof(void *) ||
        !(layout == XXEMUL_STATE_LAYOUT ? struct_size == XXEMUL_STATE_CORE_SIZE :
          layout == XXEMUL_STATE_LAYOUT_NO_YMM && struct_size != XXEMUL_STATE_CORE_SIZE &&
          xxemul_state_avx_size(struct_size, XXEMUL_STATE_CORE_SIZE, 1u + XXEMUL_DPMI_TRANSITIONS))) {
        xxemul_state_message(error, error_size, "The state file was written by a different emulator build");
        goto done;
    }
    /* The execution mode moves while a guest runs (x86 real/protected 16/32-bit
     * code, ARM/Thumb interworking), so modes are compared by family. An x86
     * machine may load a state saved under another CPU model (xxemul_set_cpu,
     * the frontends' CPU option): the model and its decode settings are all in
     * the saved structure and the decode cache is dropped below. */
    if (arch != (uint32_t)emulator->arch ||
        (cpu_id != (uint32_t)emulator->cpu_id && arch != (uint32_t)XXEMUL_ARCH_X86) ||
        xxemul_state_mode_family(mode) != xxemul_state_mode_family((uint32_t)emulator->mode)) {
        xxemul_state_message(error, error_size,
                             "The state file is for another machine (arch %u mode 0x%x cpu 0x%x; this one is arch %u mode 0x%x cpu 0x%x)",
                             (unsigned)arch, (unsigned)mode, (unsigned)cpu_id, (unsigned)emulator->arch,
                             (unsigned)emulator->mode, (unsigned)emulator->cpu_id);
        goto done;
    }
    if (region_address != emulator->region_address || region_size != (uint64_t)emulator->region_size) {
        xxemul_state_message(error, error_size,
                             "The state file has %llu bytes of memory at 0x%llx; this machine has %llu at 0x%llx",
                             (unsigned long long)region_size, (unsigned long long)region_address,
                             (unsigned long long)emulator->region_size, (unsigned long long)emulator->region_address);
        goto done;
    }

    /* 2. Chunks, then the checksum over everything before "END ". */
    status = XXEMUL_STATUS_INVALID_IMAGE;
    while (!ended) {
        size_t chunk_start = cursor.offset;
        const uint8_t *tag = xxemul_state_take(&cursor, 4u);
        uint64_t size;
        const uint8_t *payload;
        xxemul_state_chunk *slot = NULL;
        (void)xxemul_state_get_u32(&cursor);
        size = xxemul_state_get_u64(&cursor);
        if (cursor.failed || size > (uint64_t)(cursor.size - cursor.offset)) {
            xxemul_state_message(error, error_size, "The state file is truncated");
            goto done;
        }
        payload = xxemul_state_take(&cursor, (size_t)size);
        if (!memcmp(tag, "END ", 4u)) {
            xxemul_state_cursor end = {payload, (size_t)size, 0u, 0};
            if (size != 8u || xxemul_state_get_u64(&end) != xxemul_state_hash(file, chunk_start)) {
                xxemul_state_message(error, error_size, "The state file is corrupt (checksum mismatch)");
                goto done;
            }
            ended = 1;
        } else if (!memcmp(tag, "CORE", 4u)) slot = &core;
        else if (!memcmp(tag, "RAM ", 4u)) slot = &ram;
        else if (!memcmp(tag, "VGAP", 4u)) slot = &vga;
        else if (!memcmp(tag, "EMS ", 4u)) slot = &ems;
        else if (!memcmp(tag, "XMS ", 4u)) slot = &xms;
        else if (!memcmp(tag, "DOSS", 4u)) slot = &dos;
        else if (!memcmp(tag, "LNX ", 4u)) slot = &lnx;
        else if (!memcmp(tag, "WIN ", 4u)) slot = &win;
        else if (!memcmp(tag, "XTRA", 4u)) slot = &extra;
        else {
            xxemul_state_message(error, error_size, "The state file has an unknown '%.4s' section", (const char *)tag);
            goto done;
        }
        if (slot) {
            if (slot->present) {
                xxemul_state_message(error, error_size, "The state file repeats its '%.4s' section", (const char *)tag);
                goto done;
            }
            slot->data = payload;
            slot->size = (size_t)size;
            slot->present = 1;
        }
    }
    if (!core.present || core.size != struct_size || !ram.present ||
        !xxemul_state_get_ram(ram.data, ram.size, emulator->region_size, NULL) ||
        (vga.present && vga.size != xxemul_vga_planar_state_size()) ||
        !lnx.present != (backend != XXEMUL_STATE_BACKEND_LINUX) || !win.present != (backend != XXEMUL_STATE_BACKEND_WINDOWS) ||
        ((lnx.present || win.present) && dos.present)) {
        xxemul_state_message(error, error_size, "The state file is malformed");
        goto done;
    }

    /* 3. Everything that can fail happens before the live machine changes. */
    shadow = (xxemul *)malloc(sizeof(*shadow));
    if (!shadow) {
        status = XXEMUL_STATUS_OUT_OF_MEMORY;
        xxemul_state_message(error, error_size, "Out of memory while loading the machine state");
        goto done;
    }
    xxemul_state_avx_core(shadow, core.data, core.size);
    if (shadow->arch == XXEMUL_ARCH_X86) {
        xxemul_state_normalize_x87(shadow);
    }
    if (shadow->in_step) {
        xxemul_state_message(error, error_size, "The state file is malformed");
        goto done;
    }
    if (vga.present && !emulator->vga_planar) {
        new_vga = (xxemul_vga_planar *)xx_mem_calloc(1u, xxemul_vga_planar_state_size());
        if (!new_vga) {
            status = XXEMUL_STATUS_OUT_OF_MEMORY;
            xxemul_state_message(error, error_size, "Out of memory while loading the machine state");
            goto done;
        }
    }
    if (shadow->key_head >= sizeof(shadow->key_queue) / sizeof(shadow->key_queue[0]) ||
        shadow->key_count > sizeof(shadow->key_queue) / sizeof(shadow->key_queue[0]) ||
        shadow->console_size > sizeof(shadow->console_line) || shadow->console_taken > shadow->console_size) {
        status = XXEMUL_STATUS_INVALID_IMAGE;
        xxemul_state_message(error, error_size, "The state file is malformed");
        goto done;
    }
    if ((ems.present && !(new_ems = xxemul_state_get_ems(ems.data, ems.size, emulator->region_size, &status))) ||
        (xms.present && !(new_xms = xxemul_state_get_xms(xms.data, xms.size, &status)))) {
        xxemul_state_message(error, error_size, status == XXEMUL_STATUS_OUT_OF_MEMORY ? "Out of memory while loading the machine state"
                                                                                     : "The state file is malformed");
        goto done;
    }
    if (accept_extra && !accept_extra(extra_context, extra.present ? extra.data : NULL, extra.present ? extra.size : 0u)) {
        status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        xxemul_state_message(error, error_size, "The state file does not belong to this kind of machine");
        goto done;
    }
#if XXEMUL_ENABLE_MSDOS
    if (dos.present) {
        if (!shadow->dos_mode) {
            xxemul_state_message(error, error_size, "The state file is malformed");
            goto done;
        }
        status = xxemul_dos_files_state_prepare(emulator, dos.data, dos.size, &dos_prepared, error, error_size);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
#else
    if (dos.present) {
        status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        xxemul_state_message(error, error_size, "This build has no MS-DOS support");
        goto done;
    }
#endif
#if XXEMUL_ENABLE_ELF
    /* Last: nothing after it can fail, so a prepared process is always committed. */
    if (lnx.present) {
        status = xxemul_linux_state_prepare(emulator, lnx.data, lnx.size, &linux_prepared, error, error_size);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
#endif
#if XXEMUL_ENABLE_WINDOWS
    /* Last: nothing after it can fail, so a prepared process is always committed. */
    if (win.present) {
        status = xxemul_windows_state_prepare(emulator, win.data, win.size, &windows_prepared, error, error_size);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
#endif

    /* 4. Commit. Pointer fix-up: take the saved structure, then put back every
     * host-owned field of the live emulator (XXEMUL_STATE_HOST_FIELDS). */
    xxemul_state_free_ems(emulator->dos_ems);
    xxemul_state_free_xms(emulator->dos_xms);
    emulator->dos_ems = new_ems;
    emulator->dos_xms = new_xms;
    new_ems = NULL;
    new_xms = NULL;
    xxemul_state_copy_host_fields(shadow, emulator);
    memcpy(emulator, shadow, sizeof(*emulator));
    if (!emulator->dos_clock_step) emulator->dos_clock_part = 0u; /* whole clocks */
    (void)xxemul_state_get_ram(ram.data, ram.size, emulator->region_size, emulator->region_data);
    if (vga.present) {
        if (!emulator->vga_planar) {
            emulator->vga_planar = new_vga;
            new_vga = NULL;
        }
        memcpy(emulator->vga_planar, vga.data, vga.size);
    } else if (emulator->vga_planar) {
        /* The saved machine never entered a planar mode. */
        xx_mem_free(emulator->vga_planar);
        emulator->vga_planar = NULL;
    }
    /* Decoded instructions of the replaced memory are stale; the cache is rebuilt lazily. */
    xx_mem_free(emulator->x86_decode_cache);
    emulator->x86_decode_cache = NULL;
#if XXEMUL_ENABLE_M68K
    xx_mem_free(emulator->m68k_fast_cache);
    emulator->m68k_fast_cache = NULL;
#endif
#if XXEMUL_ENABLE_MSDOS
    if (dos_prepared) {
        xxemul_dos_files_state_commit(emulator, dos_prepared);
        dos_prepared = NULL;
    } else if (emulator->dos_mode) {
        /* The saved machine had no DOS process session. */
        xxemul_dos_files_stop(emulator);
    }
#endif
#if XXEMUL_ENABLE_ELF
    if (linux_prepared) {
        xxemul_linux_state_commit(emulator, linux_prepared);
        linux_prepared = NULL;
    }
#endif
#if XXEMUL_ENABLE_WINDOWS
    if (windows_prepared) {
        xxemul_windows_state_commit(emulator, windows_prepared);
        windows_prepared = NULL;
    }
#endif
    status = XXEMUL_STATUS_OK;

done:
#if XXEMUL_ENABLE_MSDOS
    if (dos_prepared) xxemul_dos_files_state_discard(dos_prepared);
#endif
#if XXEMUL_ENABLE_ELF
    if (linux_prepared) xxemul_linux_state_discard(linux_prepared);
#endif
#if XXEMUL_ENABLE_WINDOWS
    if (windows_prepared) xxemul_windows_state_discard(windows_prepared);
#endif
    xx_mem_free(new_vga);
    xxemul_state_free_ems(new_ems);
    xxemul_state_free_xms(new_xms);
    free(shadow);
    free(file);
    return status;
}

xxemul_status xxemul_load_state(xxemul *emulator, const char *path)
{
    return xxemul_load_state_ex(emulator, path, NULL, NULL, NULL, 0u);
}
