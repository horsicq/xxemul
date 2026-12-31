/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_STATE_H
#define XXEMUL_STATE_H

/* Internal helpers of the machine save-state (xxemul_save_state / xxemul_load_state).
 * A growable little-endian byte buffer for writing and a bounded cursor for
 * reading; the core (xxemul_state.inc) and each backend serializer share them. */

#include "xxemul/xxemul.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xxemul_state_avx.h"

/* Preserve the CORE layout across the addition of host profiling data. */
#define XXEMUL_STATE_CORE_SIZE offsetof(xxemul, memory_metrics)

typedef struct xxemul_state_buffer {
    uint8_t *data;
    size_t size, capacity;
    int failed; /* an allocation failed; the content is unusable */
} xxemul_state_buffer;

typedef struct xxemul_state_cursor {
    const uint8_t *data;
    size_t size, offset;
    int failed; /* a read ran past the end; every later read yields zeros */
} xxemul_state_cursor;

static inline void xxemul_state_message(char *error, size_t error_size, const char *format, ...)
{
    va_list arguments;
    if (!error || !error_size) return;
    va_start(arguments, format);
    vsnprintf(error, error_size, format, arguments);
    va_end(arguments);
}

static inline void xxemul_state_buffer_free(xxemul_state_buffer *buffer)
{
    free(buffer->data);
    buffer->data = NULL;
    buffer->size = buffer->capacity = 0u;
}

static inline uint8_t *xxemul_state_reserve(xxemul_state_buffer *buffer, size_t size)
{
    uint8_t *start;
    if (buffer->failed) return NULL;
    if (size > SIZE_MAX - buffer->size) {
        buffer->failed = 1;
        return NULL;
    }
    if (buffer->size + size > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity : 4096u;
        uint8_t *grown;
        while (capacity < buffer->size + size) {
            if (capacity > SIZE_MAX / 2u) {
                capacity = buffer->size + size;
                break;
            }
            capacity *= 2u;
        }
        grown = (uint8_t *)realloc(buffer->data, capacity);
        if (!grown) {
            buffer->failed = 1;
            return NULL;
        }
        buffer->data = grown;
        buffer->capacity = capacity;
    }
    start = buffer->data + buffer->size;
    buffer->size += size;
    return start;
}

static inline void xxemul_state_put(xxemul_state_buffer *buffer, const void *bytes, size_t size)
{
    uint8_t *target = xxemul_state_reserve(buffer, size);
    if (target && size) memcpy(target, bytes, size);
}

static inline void xxemul_state_put_u8(xxemul_state_buffer *buffer, uint8_t value)
{
    xxemul_state_put(buffer, &value, 1u);
}

static inline void xxemul_state_put_u16(xxemul_state_buffer *buffer, uint16_t value)
{
    uint8_t bytes[2] = {(uint8_t)value, (uint8_t)(value >> 8u)};
    xxemul_state_put(buffer, bytes, sizeof(bytes));
}

static inline void xxemul_state_put_u32(xxemul_state_buffer *buffer, uint32_t value)
{
    uint8_t bytes[4] = {(uint8_t)value, (uint8_t)(value >> 8u), (uint8_t)(value >> 16u), (uint8_t)(value >> 24u)};
    xxemul_state_put(buffer, bytes, sizeof(bytes));
}

static inline void xxemul_state_put_u64(xxemul_state_buffer *buffer, uint64_t value)
{
    xxemul_state_put_u32(buffer, (uint32_t)value);
    xxemul_state_put_u32(buffer, (uint32_t)(value >> 32u));
}

/* A string is a u32 byte count (0xffffffff for NULL) and the bytes, no terminator. */
static inline void xxemul_state_put_string(xxemul_state_buffer *buffer, const char *text)
{
    size_t length;
    if (!text) {
        xxemul_state_put_u32(buffer, UINT32_MAX);
        return;
    }
    length = strlen(text);
    if (length >= UINT32_MAX) {
        buffer->failed = 1;
        return;
    }
    xxemul_state_put_u32(buffer, (uint32_t)length);
    xxemul_state_put(buffer, text, length);
}

static inline const uint8_t *xxemul_state_take(xxemul_state_cursor *cursor, size_t size)
{
    const uint8_t *start;
    if (cursor->failed || size > cursor->size - cursor->offset) {
        cursor->failed = 1;
        return NULL;
    }
    start = cursor->data + cursor->offset;
    cursor->offset += size;
    return start;
}

static inline void xxemul_state_get(xxemul_state_cursor *cursor, void *bytes, size_t size)
{
    const uint8_t *source = xxemul_state_take(cursor, size);
    if (source) memcpy(bytes, source, size);
    else memset(bytes, 0, size);
}

static inline uint8_t xxemul_state_get_u8(xxemul_state_cursor *cursor)
{
    uint8_t value;
    xxemul_state_get(cursor, &value, 1u);
    return value;
}

static inline uint16_t xxemul_state_get_u16(xxemul_state_cursor *cursor)
{
    uint8_t bytes[2];
    xxemul_state_get(cursor, bytes, sizeof(bytes));
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8u));
}

static inline uint32_t xxemul_state_get_u32(xxemul_state_cursor *cursor)
{
    uint8_t bytes[4];
    xxemul_state_get(cursor, bytes, sizeof(bytes));
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8u) | ((uint32_t)bytes[2] << 16u) | ((uint32_t)bytes[3] << 24u);
}

static inline uint64_t xxemul_state_get_u64(xxemul_state_cursor *cursor)
{
    uint64_t low = xxemul_state_get_u32(cursor);
    return low | ((uint64_t)xxemul_state_get_u32(cursor) << 32u);
}

/* Returns a malloc'ed NUL-terminated copy, or NULL for a saved NULL string
 * (then *present is 0). A string longer than `limit` fails the cursor. */
static inline char *xxemul_state_get_string(xxemul_state_cursor *cursor, size_t limit, int *present)
{
    uint32_t length = xxemul_state_get_u32(cursor);
    const uint8_t *bytes;
    char *text;
    if (present) *present = 0;
    if (cursor->failed || length == UINT32_MAX) return NULL;
    if (length > limit) {
        cursor->failed = 1;
        return NULL;
    }
    bytes = xxemul_state_take(cursor, length);
    if (!bytes && length) return NULL;
    text = (char *)malloc((size_t)length + 1u);
    if (!text) {
        cursor->failed = 1;
        return NULL;
    }
    if (length) memcpy(text, bytes, length);
    text[length] = '\0';
    if (present) *present = 1;
    return text;
}

/* Structures stored raw carry padding bytes that hold whatever the stack held
 * when they were assigned. Rewriting such a value field by field into zeroed
 * storage makes a state file depend on the machine state alone. */
#define XXEMUL_STATE_SCRUB_BEGIN(type, object) \
    do { \
        type scrub_source_; \
        type *scrub_target_ = (object); \
        memcpy(&scrub_source_, scrub_target_, sizeof(scrub_source_)); \
        memset(scrub_target_, 0, sizeof(*scrub_target_));
#define XXEMUL_STATE_SCRUB_FIELD(field) memcpy(&scrub_target_->field, &scrub_source_.field, sizeof(scrub_source_.field));
#define XXEMUL_STATE_SCRUB_END() \
    } while (0)

#ifdef XXEMUL_INTERNAL_H
/* Shared with the recursive Windows process-tree serializer. These are internal
 * format helpers, not public API; the containing state header authenticates the
 * complete machine and its layout version. */
void xxemul_state_clear_host_fields(xxemul *target);
void xxemul_state_copy_host_fields(xxemul *target, const xxemul *source);
void xxemul_state_scrub(xxemul *copy);
void xxemul_state_normalize_x87(xxemul *emulator);
void xxemul_state_put_memory(xxemul_state_buffer *out, const uint8_t *data, size_t total);
int xxemul_state_get_ram(const uint8_t *payload, size_t payload_size, size_t region_size, uint8_t *target);

static inline void xxemul_state_scrub_segments(xxemul_x86_segment_cache *segments, size_t count)
{
    size_t index;
    for (index = 0u; index < count; ++index) {
        XXEMUL_STATE_SCRUB_BEGIN(xxemul_x86_segment_cache, &segments[index])
        XXEMUL_STATE_SCRUB_FIELD(base)
        XXEMUL_STATE_SCRUB_FIELD(limit)
        XXEMUL_STATE_SCRUB_FIELD(access)
        XXEMUL_STATE_SCRUB_FIELD(flags)
        XXEMUL_STATE_SCRUB_FIELD(valid)
        XXEMUL_STATE_SCRUB_END();
    }
}

static inline void xxemul_state_scrub_x86(xxemul_x86_state *state)
{
    XXEMUL_STATE_SCRUB_BEGIN(xxemul_x86_state, state)
    XXEMUL_STATE_SCRUB_FIELD(gpr)
    XXEMUL_STATE_SCRUB_FIELD(ip)
    XXEMUL_STATE_SCRUB_FIELD(flags)
    XXEMUL_STATE_SCRUB_FIELD(segment)
    XXEMUL_STATE_SCRUB_FIELD(xmm)
    XXEMUL_STATE_SCRUB_FIELD(ymm_hi)
    XXEMUL_STATE_SCRUB_END();
}
#endif

/* ---- backend serializers ---------------------------------------------------
 * Each follows the same three-step, transactional contract:
 *   save:    append the backend's state to `out` (no live state changes);
 *   prepare: parse `data` and build a complete detached replacement, re-opening
 *            host files by path; the live machine is untouched, so a failure
 *            leaves it running;
 *   commit:  swap the replacement in (cannot fail), or discard it. */

struct xxemul;

/* MS-DOS process session (xxemul_dos_files.c): drives, open handles, FCB files,
 * directory searches, the EXEC parent stack and the attached floppy paths. */
int xxemul_dos_files_state_present(struct xxemul *emulator);
xxemul_status xxemul_dos_files_state_save(struct xxemul *emulator, xxemul_state_buffer *out, char *error, size_t error_size);
xxemul_status xxemul_dos_files_state_prepare(struct xxemul *emulator, const uint8_t *data, size_t size, void **prepared,
                                             char *error, size_t error_size);
void xxemul_dos_files_state_commit(struct xxemul *emulator, void *prepared);
void xxemul_dos_files_state_discard(void *prepared);
/* Remember the host path of the raw floppy image attached to drive 0 (A) or 1 (B). */
void xxemul_dos_files_note_floppy(struct xxemul *emulator, unsigned drive, const char *path);

/* Linux/FreeBSD ELF process (xxemul_linux.c): descriptors with their file
 * content, mappings, the pending execve record, the FAT image mount and the ELF
 * loader cursor. The process object is restored in place: its address is kept. */
xxemul_status xxemul_linux_state_save(struct xxemul *emulator, xxemul_state_buffer *out, char *error, size_t error_size);
xxemul_status xxemul_linux_state_prepare(struct xxemul *emulator, const uint8_t *data, size_t size, void **prepared,
                                         char *error, size_t error_size);
void xxemul_linux_state_commit(struct xxemul *emulator, void *prepared);
void xxemul_linux_state_discard(void *prepared);

/* Windows process: fixed CPU/thread/scheduler state plus detached owned resources.
 * Host files are reopened without truncation and verified before commit. */
xxemul_status xxemul_windows_state_save(struct xxemul *emulator, xxemul_state_buffer *out, char *error, size_t error_size);
xxemul_status xxemul_windows_state_prepare(struct xxemul *emulator, const uint8_t *data, size_t size, void **prepared,
                                           char *error, size_t error_size);
void xxemul_windows_state_commit(struct xxemul *emulator, void *prepared);
void xxemul_windows_state_discard(void *prepared);

/* EGA/VGA planar video memory (xxemul_display.c): its byte size, for the blob. */
size_t xxemul_vga_planar_state_size(void);

#endif
