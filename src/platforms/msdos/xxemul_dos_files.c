/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul_dos_files.h"
#include "platforms/xxemul_host_path.h"
#include "platforms/xxemul_fat.h"
#include "xxemul_internal.h"
#include "xxemul_state.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <stdatomic.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#endif

#define DOS_MAX_HANDLES 64u
#define DOS_MAX_PATH 2048u
#define DOS_MAX_GUEST_PATH 260u
#define DOS_DRIVE_COUNT 26u
#define DOS_WORKDIR_DRIVE 2u
#define DOS_CURRENT_DIRECTORY_SIZE 64u
#define DOS_MAX_FILE_SIZE (64u * 1024u * 1024u)
#define DOS_MAX_SEARCH_RESULTS 4096u
#define DOS_MAX_SEARCHES 16u
#define DOS_CF UINT64_C(1)
#define DOS_NULL_DEVICE_INFO 0x80c4u
#define DOS_PRINTER_DEVICE_INFO 0x80c0u
#define DOS_SFT_SEGMENT 0x0600u
#define DOS_SFT_TABLE_PARAGRAPHS 0x0040u
#define DOS_SFT_ENTRIES_PER_TABLE 16u
#define DOS_SFT_ENTRY_SIZE 0x3bu
#define DOS_LOL_SEGMENT 0x0720u
#define DOS_LOL_OFFSET 0x0002u
#define DOS_JFT_SEGMENT 0x0730u
#define DOS_MAX_PROCESS_DEPTH 8u
#define DOS_MAX_FCB_FILES 16u
#define DOS_FCB_SIZE 37u
#define DOS_FCB_TOKEN_OFFSET 24u
#define DOS_INITIAL_ENV_ADDRESS 0x7000u
#define DOS_INITIAL_ENV_SIZE 512u
/* COMSPEC. EXEC falls back to the built-in interpreter when the drive has no such file. */
#define DOS_SHELL_PATH "C:\\COMMAND.COM"
#include "xxemul_dos_command_com.inc"

static uint16_t dos_word(const uint8_t *p);

typedef struct dos_handle {
    xx_io_device *device;
    uint16_t device_info;
    uint8_t access;
    char *host_path;
    uint8_t no_inherit;
    uint8_t sft;
    uint8_t drive;
    uint16_t owner;
    /* Nonzero for a standard device: 1 + its system file (0..2 CON, 3 AUX, 4 PRN).
     * Such an entry has no host device; it can be duplicated, forced and closed. */
    uint8_t standard;
} dos_handle;

static int dos_handle_open(const dos_handle *handle)
{
    return handle->device != NULL || handle->standard != 0u;
}

static void dos_standard_handle(dos_handle *handle, unsigned index)
{
    memset(handle, 0, sizeof(*handle));
    handle->standard = (uint8_t)(index + 1u);
    handle->sft = (uint8_t)index;
    handle->access = 2u;
    handle->device_info = index == 4u ? 0xa0c0u : index == 3u ? 0x80c0u : 0x80d3u;
}

static void dos_standard_handles(dos_handle *handles)
{
    unsigned index;
    for (index = 0u; index < 5u; ++index) dos_standard_handle(&handles[index], index);
}

typedef struct dos_search {
    uint32_t dta;
    uint8_t (*records)[43];
    size_t count;
    size_t next_record;
    struct dos_search *next;
} dos_search;

typedef struct dos_fcb_file {
    xx_io_device *device;
    uint32_t token;
    unsigned process_depth;
    char host_path[DOS_MAX_PATH]; /* the open host file, so a save-state can re-open it */
} dos_fcb_file;

typedef struct dos_temp_attributes {
    char path[DOS_MAX_PATH];
    uint16_t attributes;
    struct dos_temp_attributes *next;
} dos_temp_attributes;

typedef struct dos_parent {
    uint16_t process_psp;
    xxemul_x86_state state;
    xxemul_x86_segment_cache segments[6];
    xxemul_mode mode;
    uint16_t psp, dta_segment, dta_offset;
    uint8_t dta_selector;
    uint8_t vectors[12];
    dos_handle handles[DOS_MAX_HANDLES];
    dos_search *searches;
    uint32_t input_buffer;
    uint8_t input_count, input_pending, flush_pending, flush_function;
    uint16_t flush_cs, flush_ip, flush_ds, flush_dx;
    /* CPU tables of the parent: a child that became the DPMI client leaves protected mode on exit. */
    uint32_t cr0, gdtr_base, idtr_base, ldtr_base, ldtr_limit, tr_base, tr_limit;
    uint16_t gdtr_limit, idtr_limit, ldtr_selector, tr_selector;
    uint8_t dpmi_prepared;
} dos_parent;

typedef struct dos_drive {
    char root[DOS_MAX_PATH];
    char directory[DOS_CURRENT_DIRECTORY_SIZE];
    /* When set, this letter is a mounted FAT disk image: file access goes
     * through the FAT driver rather than a host directory (root is empty). */
    xxemul_fat *image;
    uint8_t image_writable;
    char image_path[DOS_MAX_PATH]; /* host path of the mounted image, so a save-state can re-attach it */
} dos_drive;

/* A protected-mode parent can be suspended in a real-mode EXEC.
 * Keep only the DPMI host tables, active heap and transition state.
 * DOS handles, interrupts and conventional memory remain shared. */
enum { DPMI_TABLE_START = 0x100000, DPMI_STACK_START = 0xe0000 };
typedef struct dos_suspended_client {
    uint8_t allocation[offsetof(xxemul, dos_segments) - offsetof(xxemul, dos_dpmi_next_selector)];
    uint8_t dispatch[offsetof(xxemul, dos_dpmi_owner_depth) + 1u - offsetof(xxemul, dos_dpmi_callbacks)];
    uint8_t stacks[XXEMUL_DPMI_TRANSITIONS * 0x1000u];
    uint8_t prepared, client32;
    uint32_t bytes;
    uint8_t region[];
} dos_suspended_client;

typedef struct dos_session {
    xxemul *emulator;
    dos_drive drives[DOS_DRIVE_COUNT];
    char program_host[DOS_MAX_PATH]; /* the started program's host path */
    uint16_t process_psp;            /* the PSP EXEC (or the start) made for the running program */
    /* What DOS keeps at PSP:2Eh: each PSP's registers at its last real-mode INT 21h. */
    struct {
        uint16_t psp, ax, bx, cx, dx, si, di, bp, ds, es, ss, frame;
    } calls[16];
    uint8_t call_next;
    uint8_t program_on_drive;        /* its environment name lies on a mounted drive */
    uint8_t current_drive;
    dos_handle handles[DOS_MAX_HANDLES];
    dos_fcb_file fcb_files[DOS_MAX_FCB_FILES];
    uint32_t next_fcb_token;
    uint16_t allocation_strategy;
    dos_search *searches;
    dos_temp_attributes *temp_attributes;
    uint32_t temp_sequence;
    uint32_t input_buffer;
    uint8_t input_count;
    uint8_t input_pending;
    uint8_t flush_pending;
    uint8_t flush_function;
    uint16_t flush_cs, flush_ip, flush_ds, flush_dx;
    dos_parent parents[DOS_MAX_PROCESS_DEPTH];
    unsigned depth;
    uint16_t child_status;
    char floppy_path[2][DOS_MAX_PATH]; /* raw floppy images attached to A: and B:, for a save-state */
    struct dos_session *next;
    /* Kept out of the flat DOS session record, like other dynamic storage. */
    dos_suspended_client *suspended[DOS_MAX_PROCESS_DEPTH];
} dos_session;

typedef struct dos_file_metadata {
    uint16_t attributes;
    uint16_t time;
    uint16_t date;
    uint32_t size;
} dos_file_metadata;

static dos_session *dos_sessions;
#if defined(_WIN32)
static SRWLOCK dos_sessions_lock = SRWLOCK_INIT;
#else
static atomic_flag dos_sessions_lock = ATOMIC_FLAG_INIT;
#endif

static void dos_lock(void)
{
#if defined(_WIN32)
    AcquireSRWLockExclusive(&dos_sessions_lock);
#else
    while (atomic_flag_test_and_set_explicit(&dos_sessions_lock, memory_order_acquire)) {
    }
#endif
}

static void dos_unlock(void)
{
#if defined(_WIN32)
    ReleaseSRWLockExclusive(&dos_sessions_lock);
#else
    atomic_flag_clear_explicit(&dos_sessions_lock, memory_order_release);
#endif
}

static dos_session *dos_find(xxemul *emulator)
{
    dos_session *session;

    for (session = dos_sessions; session != NULL; session = session->next) {
        if (session->emulator == emulator) {
            return session;
        }
    }
    return NULL;
}

/* Called with dos_sessions_lock held. Input-only sessions have no root and
 * therefore cannot resolve host files until xxemul_start_process is called. */
static dos_session *dos_find_or_create(xxemul *emulator)
{
    dos_session *session = dos_find(emulator);
    if (!session) {
        session = (dos_session *)calloc(1u, sizeof(*session));
        if (!session) return NULL;
        session->emulator = emulator;
        session->next = dos_sessions;
        dos_sessions = session;
    }
    return session;
}

/* Each process has its own handle table and path strings, but inherited
 * handles retain the same open description (and therefore file cursor). */
static int dos_drop_handle(dos_session *session, unsigned handle)
{
    xx_io_device *device = session->handles[handle].device;
    unsigned i, level;
    session->handles[handle].device = NULL;
    session->handles[handle].standard = 0u;
    free(session->handles[handle].host_path);
    session->handles[handle].host_path = NULL;
    session->handles[handle].no_inherit = 0;
    if (!device) return 0;
    for (i = 0u; i < DOS_MAX_HANDLES; ++i)
        if (session->handles[i].device == device) return 0;
    for (level = 0; level < session->depth; ++level)
        for (i = 0u; i < DOS_MAX_HANDLES; ++i)
            if (session->parents[level].handles[i].device == device) return 0;
    return xx_io_close(device);
}

static void dos_close_fcb_files(dos_session *session, unsigned depth)
{
    size_t index;
    for (index = 0; index < DOS_MAX_FCB_FILES; ++index) {
        dos_fcb_file *file = &session->fcb_files[index];
        if (file->device && file->process_depth >= depth) {
            xx_io_close(file->device);
            file->device = NULL;
        }
    }
}

static uint16_t dos_free_sft(const dos_session *session)
{
    unsigned index, i, level;
    for (index = 5u; index < DOS_MAX_HANDLES; ++index) {
        int used = 0;
        for (i = 0u; i < DOS_MAX_HANDLES; ++i)
            if (session->handles[i].device && session->handles[i].sft == index) used = 1;
        for (level = 0; level < session->depth; ++level)
            for (i = 0u; i < DOS_MAX_HANDLES; ++i)
                if (session->parents[level].handles[i].device && session->parents[level].handles[i].sft == index) used = 1;
        if (!used) return (uint16_t)index;
    }
    return DOS_MAX_HANDLES;
}

static void dos_forget_temp_attributes(dos_session *session, const char *host)
{
    dos_temp_attributes **link;
    for (link = &session->temp_attributes; *link; link = &(*link)->next)
        if (!strcmp((*link)->path, host)) {
            dos_temp_attributes *entry = *link;
            *link = entry->next;
            free(entry);
            return;
        }
}

static void dos_result(xxemul *emulator, uint16_t value, int error)
{
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, value);
    if (error) {
        emulator->x86.flags |= DOS_CF;
    } else {
        emulator->x86.flags &= ~DOS_CF;
    }
}

static void xxemul_dos_write_word(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8u);
}

static uint32_t dos_jft_address(const xxemul *emulator, uint16_t handle)
{
    const uint8_t *psp = emulator->region_data + ((uint32_t)emulator->psp_segment << 4u);
    uint16_t offset = (uint16_t)(psp[0x34] | ((uint16_t)psp[0x35] << 8u));
    uint16_t segment = (uint16_t)(psp[0x36] | ((uint16_t)psp[0x37] << 8u));
    return xxemul_dos_linear(segment, (uint16_t)(offset + handle));
}

static uint16_t dos_jft_count(const xxemul *emulator)
{
    const uint8_t *psp = emulator->region_data + ((uint32_t)emulator->psp_segment << 4u);
    uint16_t count = (uint16_t)(psp[0x32] | ((uint16_t)psp[0x33] << 8u));
    return count < DOS_MAX_HANDLES ? count : DOS_MAX_HANDLES;
}

static uint16_t dos_free_handle(const xxemul *emulator, const dos_session *session)
{
    uint16_t count = dos_jft_count(emulator);
    uint16_t handle;
    for (handle = 0u; handle < count; ++handle) {
        if (!dos_handle_open(&session->handles[handle])) return handle;
    }
    return DOS_MAX_HANDLES;
}

static void dos_set_jft_entry(xxemul *emulator, uint16_t handle, uint8_t sft)
{
    emulator->region_data[dos_jft_address(emulator, handle)] = sft;
    if (handle < 20u) {
        emulator->region_data[xxemul_dos_linear(emulator->psp_segment, (uint16_t)(0x18u + handle))] = sft;
    }
}

static int dos_guest_name_segment(xxemul *emulator, uint16_t segment, uint16_t offset, char *buffer, size_t capacity)
{
    size_t index;

    for (index = 0u; index + 1u < capacity; ++index) {
        uint8_t c = emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + index))];
        buffer[index] = (char)c;
        if (c == 0u) {
            return index != 0u;
        }
    }
    buffer[capacity - 1u] = '\0';
    return 0;
}

static int dos_guest_name_at(xxemul *emulator, uint16_t offset, char *buffer, size_t capacity)
{
    return dos_guest_name_segment(emulator, emulator->x86.segment[XXEMUL_X86_DS], offset, buffer, capacity);
}

static int dos_guest_name(xxemul *emulator, char *buffer, size_t capacity)
{
    return dos_guest_name_at(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX], buffer, capacity);
}

static int dos_path_separator(char c)
{
    return c == '/' || c == '\\';
}

static unsigned dos_drive_index(unsigned char letter)
{
    if (letter >= 'a' && letter <= 'z') letter -= 'a' - 'A';
    return letter >= 'A' && letter <= 'Z' ? (unsigned)(letter - 'A') : DOS_DRIVE_COUNT;
}

static int dos_drive_mounted(const dos_session *session, unsigned drive)
{
    return drive < DOS_DRIVE_COUNT && (session ? (session->drives[drive].root[0] != '\0' ||
                                                   session->drives[drive].image != NULL)
                                                : drive == DOS_WORKDIR_DRIVE);
}

static uint16_t dos_drive_path(const dos_session *session, const char *guest, unsigned *drive,
                               char *relative, size_t capacity)
{
    const char *cursor = guest;
    size_t used = 0;
    *drive = session ? session->current_drive : DOS_WORKDIR_DRIVE;
    if (cursor[0] && cursor[1] == ':') {
        *drive = dos_drive_index((unsigned char)cursor[0]);
        cursor += 2;
    }
    if (!dos_drive_mounted(session, *drive)) return 15u;
    if (dos_path_separator(cursor[0])) {
        if (dos_path_separator(cursor[1])) return 3u;
    } else if (session) {
        const char *directory = session->drives[*drive].directory;
        used = strlen(directory);
        if (used >= capacity) return 3u;
        memcpy(relative, directory, used);
    }

    while (*cursor) {
        while (dos_path_separator(*cursor)) ++cursor;
        const char *begin = cursor;
        while (*cursor && !dos_path_separator(*cursor)) {
            unsigned char c = (unsigned char)*cursor++;
            if (c < 32u || c == 127u || strchr(":*?\"<>|", c)) return 3u;
        }
        size_t length = (size_t)(cursor - begin);
        if (length == 0u || (length == 1u && begin[0] == '.')) continue;
        if (length == 2u && begin[0] == '.' && begin[1] == '.') {
            if (!used) return 3u;
            while (used && relative[used - 1u] != '\\') --used;
            if (used) --used;
            continue;
        }
        if (used + (used != 0u) + length >= capacity) return 3u;
        if (used) relative[used++] = '\\';
        {
            /* DOS parses a component into the padded 8.3 form, so blanks before the
             * dot and at the end are padding: "TITLE   .CDM" names TITLE.CDM. */
            size_t i, start = used;
            for (i = 0u; i < length; ++i) {
                size_t j = i;
                while (j < length && begin[j] == ' ') ++j;
                if (j > i && (j == length || begin[j] == '.')) { i = j - 1u; continue; }
                relative[used++] = begin[i];
            }
            if (used == start) { if (start) --used; }
        }
    }
    relative[used] = '\0';
    return 0u;
}

static uint16_t dos_resolve_drive(const dos_session *session, const char *guest, char *host, size_t capacity,
                                  int creating, unsigned *drive)
{
    char relative[DOS_MAX_GUEST_PATH];
    if (!session) return 3u;
    uint16_t error = dos_drive_path(session, guest, drive, relative, sizeof(relative));
    return error ? error : xxemul_host_resolve_dos(session->drives[*drive].root, relative, host, capacity, creating);
}

static uint16_t dos_resolve(const dos_session *session, const char *guest, char *host, size_t capacity, int creating)
{
    unsigned drive;
    return dos_resolve_drive(session, guest, host, capacity, creating, &drive);
}

static void dos_sft_update(xxemul *emulator, const dos_session *session, uint16_t handle);

/* The mounted FAT image for a drive, or NULL when the drive is a host directory. */
static xxemul_fat *dos_drive_image(const dos_session *session, unsigned drive)
{
    return (session && drive < DOS_DRIVE_COUNT) ? session->drives[drive].image : NULL;
}

/* The FAT file wrapped inside an image-backed handle's device, or NULL. */
static xxemul_fat_file *dos_handle_fat_file(const dos_session *session, uint16_t handle)
{
    if (!session || handle >= DOS_MAX_HANDLES) return NULL;
    if (!dos_drive_image(session, session->handles[handle].drive)) return NULL;
    if (!session->handles[handle].device || session->handles[handle].standard) return NULL;
    return (xxemul_fat_file *)session->handles[handle].device->priv;
}

/* Translate a DOS 3Dh access / 3Ch,5Bh,6Ch create mode to FAT open flags. */
static unsigned dos_fat_open_flags(uint8_t access, int creating)
{
    unsigned flags = XXEMUL_FAT_O_READ;
    if (access == 1u) flags = XXEMUL_FAT_O_WRITE;
    else if (access == 2u) flags = XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE;
    if (creating) {
        flags |= XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE;
        flags |= (creating == 3) ? XXEMUL_FAT_O_EXCL : XXEMUL_FAT_O_TRUNC;
    }
    return flags;
}

/* Map a FAT error code to the DOS INT 21h error number the caller returns. */
static uint16_t dos_fat_error(uint16_t err)
{
    switch (err) {
        case XXEMUL_FAT_OK: return 0u;
        case XXEMUL_FAT_ERR_FILE_NOT_FOUND: return 2u;
        case XXEMUL_FAT_ERR_PATH_NOT_FOUND: return 3u;
        case XXEMUL_FAT_ERR_TOO_MANY_OPEN: return 4u;
        case XXEMUL_FAT_ERR_ACCESS_DENIED: return 5u;
        case XXEMUL_FAT_ERR_WRITE_PROTECT: return 19u;
        case XXEMUL_FAT_ERR_FILE_EXISTS: return 80u;
        case XXEMUL_FAT_ERR_DISK_FULL: return 0x27u;
        default: return 5u;
    }
}

static uint16_t dos_character_device(const char *relative)
{
    const char *separator = strrchr(relative, '\\');
    const char *name = separator ? separator + 1u : relative;
    size_t length = strcspn(name, ".");

    if (length == 3u && tolower((unsigned char)name[0]) == 'n' && tolower((unsigned char)name[1]) == 'u' &&
        tolower((unsigned char)name[2]) == 'l') return DOS_NULL_DEVICE_INFO;
    if (length == 3u && tolower((unsigned char)name[0]) == 'p' && tolower((unsigned char)name[1]) == 'r' &&
        tolower((unsigned char)name[2]) == 'n') return DOS_PRINTER_DEVICE_INFO;
    if (length == 4u && tolower((unsigned char)name[0]) == 'l' && tolower((unsigned char)name[1]) == 'p' &&
        tolower((unsigned char)name[2]) == 't' && name[3] == '1') return DOS_PRINTER_DEVICE_INFO;
    return 0u;
}

static int dos_is_console(const char *relative)
{
    const char *separator = strrchr(relative, '\\');
    const char *name = separator ? separator + 1u : relative;
    return strcspn(name, ".") == 3u && toupper((unsigned char)name[0]) == 'C' && toupper((unsigned char)name[1]) == 'O' &&
           toupper((unsigned char)name[2]) == 'N';
}

static uint16_t dos_open_file_path(xxemul *emulator, dos_session *session, const char *guest, uint8_t access, int creating)
{
    char host[DOS_MAX_PATH], relative[DOS_MAX_GUEST_PATH];
    xx_io_device *device;
    char *saved_path = NULL;
    uint16_t error;
    uint16_t handle;
    uint16_t sft;
    uint16_t device_info;
    unsigned drive;
    const char *mode;

    if (session == NULL) {
        return 3u;
    }
    if (access > 2u) {
        return 12u;
    }
    /* A file open or create must end in a filename. Preserve a directory
     * suffix long enough to reject it instead of creating a file there. */
    size_t length = strlen(guest);
    if (!length || guest[length - 1u] == '/' || guest[length - 1u] == '\\') return 3u;
    error = dos_drive_path(session, guest, &drive, relative, sizeof(relative));
    if (error) return error;
    device_info = dos_character_device(relative);
    if (device_info && creating == 3) return 80u;
    if (dos_is_console(relative)) {
        /* Another handle for the console, like a duplicate of the standard ones. */
        handle = dos_free_handle(emulator, session);
        if (handle == DOS_MAX_HANDLES) return 4u;
        if (creating == 3) return 80u;
        dos_standard_handle(&session->handles[handle], access == 0u && !creating ? 0u : 1u);
        dos_set_jft_entry(emulator, handle, session->handles[handle].sft);
        dos_sft_update(emulator, session, handle);
        dos_result(emulator, handle, 0);
        return 0u;
    }
    xxemul_fat *image = device_info ? NULL : dos_drive_image(session, drive);
    if (!device_info && !image) {
        error = xxemul_host_resolve_dos(session->drives[drive].root, relative, host, sizeof(host), creating);
        if (error) return error;
    }
    handle = dos_free_handle(emulator, session);
    if (handle == DOS_MAX_HANDLES) return 4u;
    sft = dos_free_sft(session);
    if (sft == DOS_MAX_HANDLES) return 4u;
    if (device_info) {
        /* Virtual devices use the regular handle lifetime without opening a host filename.
         * Printer output is discarded when there is no attached printer. */
        device = xx_io_mem_open_ro("", 0u);
        if (!device) return 8u;
    } else if (image) {
        /* A mounted FAT disk image: open through the FAT driver and wrap the
         * file as an xx_io_device so the handle machinery below is unchanged. */
        xxemul_fat_file *fat_file = NULL;
        uint16_t fat_err = xxemul_fat_file_open(image, relative, dos_fat_open_flags(access, creating), &fat_file);
        if (fat_err) return dos_fat_error(fat_err);
        device = xxemul_fat_file_as_io(fat_file);
        if (!device) { xxemul_fat_file_close(fat_file); return 8u; }
        saved_path = (char *)malloc(strlen(relative) + 1u);
        if (!saved_path) { xx_io_close(device); return 8u; }
        memcpy(saved_path, relative, strlen(relative) + 1u);
    } else {
        saved_path = (char *)malloc(strlen(host) + 1u);
        if (!saved_path) return 8u;
        memcpy(saved_path, host, strlen(host) + 1u);
        mode = creating == 3 ? "w+bx" : creating ? "w+b" : access == 0u ? "rb" : "r+b";
        device = xxemul_host_file_open(host, mode);
        if (!device) {
            free(saved_path);
            return errno == ENOENT ? 2u : errno == EMFILE ? 4u : creating == 3 && errno == EEXIST ? 80u : 5u;
        }
    }
    session->handles[handle].device = device;
    session->handles[handle].device_info = device_info;
    session->handles[handle].access = creating ? 2u : access;
    session->handles[handle].host_path = saved_path;
    session->handles[handle].no_inherit = 0;
    session->handles[handle].sft = (uint8_t)sft;
    session->handles[handle].drive = (uint8_t)drive;
    session->handles[handle].owner = emulator->psp_segment;
    if (creating && !device_info && !image) dos_forget_temp_attributes(session, host);
    dos_set_jft_entry(emulator, handle, (uint8_t)sft);
    dos_sft_update(emulator, session, handle);
    dos_result(emulator, handle, 0);
    return 0u;
}

static uint16_t dos_open_file(xxemul *emulator, dos_session *session, int creating)
{
    char guest[DOS_MAX_GUEST_PATH];
    uint8_t mode = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    uint16_t error;

    if (!dos_guest_name(emulator, guest, sizeof(guest))) {
        return 3u;
    }
    error = dos_open_file_path(emulator, session, guest, creating ? 2u : mode & 3u, creating);
    if (!error && !creating) session->handles[(uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX]].no_inherit = (mode & 0x80u) != 0;
    return error;
}

static uint16_t dos_copy_handle(xxemul *emulator, dos_session *session, uint16_t source, uint16_t destination);

static uint16_t dos_duplicate_file(xxemul *emulator, dos_session *session)
{
    uint16_t source = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t destination;

    if (!session || source >= dos_jft_count(emulator) || !dos_handle_open(&session->handles[source])) return 6u;
    destination = dos_free_handle(emulator, session);
    if (destination == DOS_MAX_HANDLES) return 4u;
    return dos_copy_handle(emulator, session, source, destination);
}

/* AH=46h: BX's open description also under CX, closing CX first. */
static uint16_t dos_force_duplicate(xxemul *emulator, dos_session *session)
{
    uint16_t source = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t destination = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t count = dos_jft_count(emulator);
    uint16_t error;

    if (!session || source >= count || destination >= count || !dos_handle_open(&session->handles[source])) return 6u;
    if (source == destination) {
        dos_result(emulator, 0x4600u, 0);
        return 0u;
    }
    if (dos_handle_open(&session->handles[destination])) {
        dos_drop_handle(session, destination);
        dos_set_jft_entry(emulator, destination, 0xffu);
    }
    error = dos_copy_handle(emulator, session, source, destination);
    if (!error) dos_result(emulator, 0x4600u, 0);
    return error;
}

static uint16_t dos_copy_handle(xxemul *emulator, dos_session *session, uint16_t source, uint16_t destination)
{
    dos_handle duplicate;
    size_t path_size;

    /* A new job-table entry refers to the same system file and cursor.
     * Each handle owns its path string, as with EXEC inheritance. */
    duplicate = session->handles[source];
    if (duplicate.host_path) {
        path_size = strlen(duplicate.host_path) + 1u;
        duplicate.host_path = (char *)malloc(path_size);
        if (!duplicate.host_path) return 8u;
        memcpy(duplicate.host_path, session->handles[source].host_path, path_size);
    }
    duplicate.no_inherit = 0u;
    session->handles[destination] = duplicate;
    dos_set_jft_entry(emulator, destination, duplicate.sft);
    dos_sft_update(emulator, session, destination);
    dos_result(emulator, destination, 0);
    return 0u;
}

static uint16_t dos_open_extended(xxemul *emulator, dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH], relative[DOS_MAX_GUEST_PATH];
    char host[DOS_MAX_PATH];
    uint16_t action = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint8_t access = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RBX] & 7u;
    uint8_t no_inherit = (emulator->x86.gpr[XXEMUL_X86_RBX] & 0x80u) != 0u;
    uint16_t error;
    uint16_t result_action;
    unsigned drive;
    int existing;
    int creating;

    if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] != 0u || (action & ~0x13u) != 0u || (action & 3u) > 2u || access > 2u) {
        return 1u;
    }
    if (session == NULL || !dos_guest_name_at(emulator, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI], guest, sizeof(guest))) {
        return 3u;
    }
    error = dos_drive_path(session, guest, &drive, relative, sizeof(relative));
    if (error) return error;
    existing = dos_character_device(relative) != 0u;
    if (!existing) {
        error = xxemul_host_resolve_dos(session->drives[drive].root, relative, host, sizeof(host), 1);
        if (error) return error;
        existing = xxemul_host_path_kind(host) == 1;
    }
    if (existing) {
        if ((action & 3u) == 0u) {
            return 80u;
        }
        creating = (action & 3u) == 2u;
        if (creating && access == 0u) {
            return 5u;
        }
        result_action = creating ? 3u : 1u;
    } else {
        if ((action & 0x10u) == 0u) {
            return 2u;
        }
        creating = 1;
        result_action = 2u;
    }
    error = dos_open_file_path(emulator, session, guest, access, creating);
    if (error == 0u) {
        session->handles[(uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX]].no_inherit = no_inherit;
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, result_action);
    }
    return error;
}

static int dos_host_metadata(const char *host, dos_file_metadata *metadata)
{
    memset(metadata, 0, sizeof(*metadata));
#if defined(_WIN32)
    {
        WIN32_FILE_ATTRIBUTE_DATA info;
        FILETIME local_time;
        wchar_t buffer[MAX_PATH];
        wchar_t *wide = xxemul_host_native_path(host, buffer, MAX_PATH);
        if (!wide) return 0;
        int ok = GetFileAttributesExW(wide, GetFileExInfoStandard, &info) != 0;
        if (wide != buffer) free(wide);
        if (!ok) return 0;
        metadata->attributes = (uint16_t)(info.dwFileAttributes & 0x37u);
        metadata->size = info.nFileSizeHigh == 0u ? info.nFileSizeLow : UINT32_MAX;
        if (FileTimeToLocalFileTime(&info.ftLastWriteTime, &local_time)) FileTimeToDosDateTime(&local_time, &metadata->date, &metadata->time);
    }
#else
    {
        struct stat info;
        struct tm local;
        const char *basename = strrchr(host, '/');
        if (stat(host, &info) != 0 || (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode))) return 0;
        metadata->attributes = S_ISDIR(info.st_mode) ? 0x10u : 0x20u;
        if ((info.st_mode & S_IWUSR) == 0) metadata->attributes |= 1u;
        if (basename != NULL && basename[1] == '.') metadata->attributes |= 2u;
        metadata->size = (uint64_t)info.st_size <= UINT32_MAX ? (uint32_t)info.st_size : UINT32_MAX;
        if (localtime_r(&info.st_mtime, &local) != NULL && local.tm_year >= 80 && local.tm_year <= 207) {
            metadata->date = (uint16_t)(((local.tm_year - 80) << 9u) | ((local.tm_mon + 1) << 5u) | local.tm_mday);
            metadata->time = (uint16_t)((local.tm_hour << 11u) | (local.tm_min << 5u) | (local.tm_sec / 2));
        }
    }
#endif
    return 1;
}

static int dos_metadata(const dos_session *session, const char *host, dos_file_metadata *metadata)
{
    const dos_temp_attributes *entry;
    if (!dos_host_metadata(host, metadata)) return 0;
    for (entry = session ? session->temp_attributes : NULL; entry; entry = entry->next)
        if (!strcmp(entry->path, host)) {
            metadata->attributes = entry->attributes;
            break;
        }
    return 1;
}

static uint16_t dos_create_temporary(xxemul *emulator, dos_session *session)
{
    char prefix[128], guest[128], host[DOS_MAX_PATH];
    uint16_t attributes = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    size_t length, i;
    unsigned attempt;
    if (!session || !dos_guest_name(emulator, prefix, sizeof(prefix))) return 3u;
    if (attributes & ~0x27u) return 5u;
    length = strlen(prefix);
    for (attempt = 0; attempt < 4096u; ++attempt) {
        uint16_t error, handle;
        dos_temp_attributes *entry = NULL;
        unsigned sequence = ++session->temp_sequence % 100000u;
        int count = snprintf(guest, sizeof(guest), "%s%sTMP%05u.TMP", prefix,
                             length && prefix[length - 1u] != '/' && prefix[length - 1u] != '\\' && prefix[length - 1u] != ':' ? "\\" : "", sequence);
        if (count < 0 || count >= (int)sizeof(guest)) return 3u;
        error = dos_resolve(session, guest, host, sizeof(host), 1);
        if (error) return error;
        if (xxemul_host_path_kind(host) != 0) continue;
        if (attributes & 6u) {
            dos_temp_attributes *p;
            size_t entries = 0u;
            for (p = session->temp_attributes; p; p = p->next) ++entries;
            if (entries >= 4096u || !(entry = (dos_temp_attributes *)calloc(1u, sizeof(*entry)))) return 8u;
            strcpy(entry->path, host);
            entry->attributes = attributes | 0x20u;
        }
        /* Exclusive creation prevents a concurrent file from being replaced
         * between the existence check and opening the chosen short name. */
        error = dos_open_file_path(emulator, session, guest, 2u, 3);
        if (error) {
            free(entry);
            if (error == 80u) continue;
            return error;
        }
        handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];
#if defined(_WIN32)
        uint16_t host_attributes = attributes | 0x20u;
        if (!xxemul_host_file_dos_attributes(host, &host_attributes, 1)) error = 5u;
#else
        if (attributes & 1u) {
            struct stat info;
            if (stat(host, &info) != 0 || chmod(host, info.st_mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) != 0) error = 5u;
        }
#endif
        if (error) {
            dos_drop_handle(session, handle);
            emulator->region_data[dos_jft_address(emulator, handle)] = 0xffu;
            if (handle < 20u) emulator->region_data[xxemul_dos_linear(emulator->psp_segment, (uint16_t)(0x18u + handle))] = 0xffu;
            dos_sft_update(emulator, session, handle);
            xxemul_host_file_remove(host);
            free(entry);
            return error;
        }
        if (entry) {
            entry->next = session->temp_attributes;
            session->temp_attributes = entry;
        }
        for (i = 0; i <= (size_t)count; ++i) emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + i))] = (uint8_t)guest[i];
        dos_sft_update(emulator, session, handle);
        return 0u;
    }
    return 80u;
}

/* AH=5B creates a compatibility-mode read/write handle, but must never
 * truncate an existing DOS name. AL is unspecified, not a subfunction. */
static uint16_t dos_create_new(xxemul *emulator, dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH], host[DOS_MAX_PATH];
    uint16_t attributes = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t error, handle;
    dos_temp_attributes *entry = NULL;
    if (!session || !dos_guest_name(emulator, guest, sizeof(guest))) return 3u;
    if (attributes & ~0x27u) return 5u;
    error = dos_resolve(session, guest, host, sizeof(host), 1);
    if (error) return error;
    if (xxemul_host_path_kind(host) != 0) return 80u;
    if (attributes & 6u) {
        dos_temp_attributes *p;
        size_t entries = 0u;
        for (p = session->temp_attributes; p; p = p->next) ++entries;
        if (entries >= 4096u || !(entry = (dos_temp_attributes *)calloc(1u, sizeof(*entry)))) return 8u;
        strcpy(entry->path, host);
        entry->attributes = attributes | 0x20u;
    }
    /* Resolve case-insensitively, then also use exclusive host creation to
     * protect against a file appearing after the initial existence check. */
    error = dos_open_file_path(emulator, session, guest, 2u, 3);
    if (error) {
        free(entry);
        return error == 2u ? 3u : error;
    }
    handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];
#if defined(_WIN32)
    uint16_t host_attributes = attributes | 0x20u;
    if (!xxemul_host_file_dos_attributes(host, &host_attributes, 1)) error = 5u;
#else
    if (attributes & 1u) {
        struct stat info;
        if (stat(host, &info) != 0 || chmod(host, info.st_mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) != 0) error = 5u;
    }
#endif
    if (error) {
        dos_drop_handle(session, handle);
        emulator->region_data[dos_jft_address(emulator, handle)] = 0xffu;
        if (handle < 20u) emulator->region_data[xxemul_dos_linear(emulator->psp_segment, (uint16_t)(0x18u + handle))] = 0xffu;
        dos_sft_update(emulator, session, handle);
        xxemul_host_file_remove(host);
        free(entry);
        return error;
    }
    if (entry) {
        entry->next = session->temp_attributes;
        session->temp_attributes = entry;
    }
    dos_sft_update(emulator, session, handle);
    return 0u;
}

static int dos_set_host_time(const char *host, uint16_t date, uint16_t clock)
{
    if ((date & 31u) == 0u || ((date >> 5u) & 15u) == 0u || ((date >> 5u) & 15u) > 12u || (clock & 31u) > 29u || ((clock >> 5u) & 63u) > 59u ||
        ((clock >> 11u) & 31u) > 23u) {
        return 0;
    }
#if defined(_WIN32)
    {
        FILETIME local_time;
        FILETIME utc_time;
        HANDLE file;
        int success;

        if (!DosDateTimeToFileTime(date, clock, &local_time) || !LocalFileTimeToFileTime(&local_time, &utc_time)) {
            return 0;
        }
        wchar_t buffer[MAX_PATH];
        wchar_t *wide = xxemul_host_native_path(host, buffer, MAX_PATH);
        if (!wide) return 0;
        file = CreateFileW(wide, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (wide != buffer) free(wide);
        if (file == INVALID_HANDLE_VALUE) {
            return 0;
        }
        success = SetFileTime(file, NULL, NULL, &utc_time) != 0;
        CloseHandle(file);
        return success;
    }
#else
    {
        struct tm local = {0};
        struct timespec times[2];
        time_t timestamp;

        local.tm_year = (int)(date >> 9u) + 80;
        local.tm_mon = (int)((date >> 5u) & 15u) - 1;
        local.tm_mday = (int)(date & 31u);
        local.tm_hour = (int)(clock >> 11u);
        local.tm_min = (int)((clock >> 5u) & 63u);
        local.tm_sec = (int)(clock & 31u) * 2;
        local.tm_isdst = -1;
        timestamp = mktime(&local);
        if (timestamp == (time_t)-1) {
            return 0;
        }
        times[0].tv_sec = 0;
        times[0].tv_nsec = UTIME_OMIT;
        times[1].tv_sec = timestamp;
        times[1].tv_nsec = 0;
        return utimensat(AT_FDCWD, host, times, 0) == 0;
    }
#endif
}

static uint8_t *dos_sft_entry(xxemul *emulator, uint16_t handle)
{
    uint16_t segment = (uint16_t)(DOS_SFT_SEGMENT + (handle / DOS_SFT_ENTRIES_PER_TABLE) * DOS_SFT_TABLE_PARAGRAPHS);
    uint16_t offset = (uint16_t)(6u + (handle % DOS_SFT_ENTRIES_PER_TABLE) * DOS_SFT_ENTRY_SIZE);
    return emulator->region_data + xxemul_dos_linear(segment, offset);
}

static void dos_sft_fill(xxemul *emulator, const dos_session *session, uint16_t handle)
{
    uint8_t *entry = dos_sft_entry(emulator, handle);
    const dos_handle *file = NULL;
    dos_file_metadata metadata;
    char native_name[DOS_MAX_GUEST_PATH];
    const char *name;
    const char *dot;
    int have_metadata;
    int64_t live_size;
    int64_t position;
    size_t index;
    unsigned level, references = 0;

    memset(entry, 0, DOS_SFT_ENTRY_SIZE);
    if (handle < 5u) {
        xxemul_dos_write_word(entry, (uint16_t)(session ? session->depth + 1u : 1u));
        xxemul_dos_write_word(entry + 2u, 2u);
        xxemul_dos_write_word(entry + 5u, 0x80d3u);
        memcpy(entry + 0x20u, "CON        ", 11u);
        return;
    }
    if (session == NULL) {
        return;
    }
    for (index = 0u; index < DOS_MAX_HANDLES; ++index)
        if (session->handles[index].device && session->handles[index].sft == handle) {
            file = &session->handles[index];
            ++references;
        }
    for (level = 0; level < session->depth; ++level)
        for (index = 0u; index < DOS_MAX_HANDLES; ++index)
            if (session->parents[level].handles[index].device && session->parents[level].handles[index].sft == handle) {
                if (!file) file = &session->parents[level].handles[index];
                ++references;
            }
    if (!file) return;
    xxemul_dos_write_word(entry, (uint16_t)references);
    xxemul_dos_write_word(entry + 2u, file->access);
    xxemul_dos_write_word(entry + 0x31u, file->owner);
    if (!file->host_path) {
        xxemul_dos_write_word(entry + 5u, file->device_info);
        memcpy(entry + 0x20u, file->device_info == DOS_PRINTER_DEVICE_INFO ? "LPT1       " : "NUL        ", 11u);
        return;
    }
    xxemul_dos_write_word(entry + 5u, file->drive);
    have_metadata = dos_metadata(session, file->host_path, &metadata);
    if (have_metadata) {
        entry[4u] = (uint8_t)metadata.attributes;
        xxemul_dos_write_word(entry + 0x0du, metadata.time);
        xxemul_dos_write_word(entry + 0x0fu, metadata.date);
    }
    /* The path metadata can lag writes buffered by an open FILE stream.  The
       SFT describes the live handle, so prefer its size while it is open. */
    live_size = xx_io_total_size(file->device);
    if (live_size >= 0 && live_size <= UINT32_MAX) {
        metadata.size = (uint32_t)live_size;
        have_metadata = 1;
    }
    if (have_metadata) {
        xxemul_dos_write_word(entry + 0x11u, (uint16_t)metadata.size);
        xxemul_dos_write_word(entry + 0x13u, (uint16_t)(metadata.size >> 16u));
    }
    position = xx_io_tell(file->device);
    if (position >= 0 && position <= UINT32_MAX) {
        xxemul_dos_write_word(entry + 0x15u, (uint16_t)position);
        xxemul_dos_write_word(entry + 0x17u, (uint16_t)((uint64_t)position >> 16u));
    }
    memset(entry + 0x20u, ' ', 11u);
    name = file->host_path;
    for (const char *cursor = name; *cursor; ++cursor)
        if (dos_path_separator(*cursor)) name = cursor + 1u;
    if (!dos_drive_image(session, file->drive)) {
        if (!xxemul_host_dos_filename(native_name, sizeof(native_name), name)) return;
        name = native_name;
    }
    dot = strrchr(name, '.');
    for (index = 0u; index < 8u && name[index] != '\0' && (dot == NULL || name + index < dot); ++index) {
        entry[0x20u + index] = (uint8_t)toupper((unsigned char)name[index]);
    }
    if (dot != NULL) {
        for (index = 0u; index < 3u && dot[index + 1u] != '\0'; ++index) {
            entry[0x28u + index] = (uint8_t)toupper((unsigned char)dot[index + 1u]);
        }
    }
}

static void dos_sft_update(xxemul *emulator, const dos_session *session, uint16_t handle)
{
    if (!session) {
        if (handle < 5u) dos_sft_fill(emulator, session, handle);
        return;
    }
    /* A closed handle keeps its old SFT index: refresh that entry too, so its reference count drops. */
    dos_sft_fill(emulator, session, session->handles[handle].sft);
}

static void dos_kernel_initialize(xxemul *emulator, dos_session *session)
{
    uint8_t *memory = emulator->region_data;
    uint8_t *lol = memory + xxemul_dos_linear(DOS_LOL_SEGMENT, DOS_LOL_OFFSET);
    uint8_t *jft = memory + xxemul_dos_linear(DOS_JFT_SEGMENT, 0u);
    uint8_t *psp = memory + xxemul_dos_linear(emulator->psp_segment, 0u);
    uint16_t table;
    uint16_t handle;

    memset(memory + xxemul_dos_linear(DOS_SFT_SEGMENT, 0u), 0, DOS_MAX_HANDLES / DOS_SFT_ENTRIES_PER_TABLE * 0x400u);
    memset(lol - 2u, 0, 0x42u);
    memset(jft, 0xff, DOS_MAX_HANDLES);
    memset(psp + 0x18u, 0xff, 20u);
    xxemul_dos_write_word(lol - 2u, (uint16_t)(emulator->psp_segment - 1u));
    xxemul_dos_write_word(lol + 4u, 0u);
    xxemul_dos_write_word(lol + 6u, DOS_SFT_SEGMENT);
    lol[0x20u] = 1u;
    lol[0x21u] = 26u;
    for (table = 0u; table < DOS_MAX_HANDLES / DOS_SFT_ENTRIES_PER_TABLE; ++table) {
        uint16_t segment = (uint16_t)(DOS_SFT_SEGMENT + table * DOS_SFT_TABLE_PARAGRAPHS);
        uint8_t *header = memory + xxemul_dos_linear(segment, 0u);
        int last = table + 1u == DOS_MAX_HANDLES / DOS_SFT_ENTRIES_PER_TABLE;
        xxemul_dos_write_word(header, last ? 0xffffu : 0u);
        xxemul_dos_write_word(header + 2u, last ? 0xffffu : (uint16_t)(segment + DOS_SFT_TABLE_PARAGRAPHS));
        xxemul_dos_write_word(header + 4u, DOS_SFT_ENTRIES_PER_TABLE);
    }
    for (handle = 0u; handle < 5u; ++handle) {
        jft[handle] = (uint8_t)handle;
        psp[0x18u + handle] = (uint8_t)handle;
        dos_sft_update(emulator, session, handle);
    }
    xxemul_dos_write_word(psp + 0x32u, DOS_MAX_HANDLES);
    xxemul_dos_write_word(psp + 0x34u, 0u);
    xxemul_dos_write_word(psp + 0x36u, DOS_JFT_SEGMENT);
}

void xxemul_dos_files_initialize_kernel(xxemul *emulator)
{
    if (emulator != NULL && emulator->dos_mode) {
        dos_kernel_initialize(emulator, NULL);
    }
}

static int dos_same_name(const char *a, const char *b)
{
    while (*a && toupper((unsigned char)*a) == toupper((unsigned char)*b)) ++a, ++b;
    return toupper((unsigned char)*a) == toupper((unsigned char)*b);
}

static uint16_t dos_file_attributes(xxemul *emulator, const dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH];
    char host[DOS_MAX_PATH];
    uint16_t error;
    dos_file_metadata metadata;

    if (session == NULL || !dos_guest_name(emulator, guest, sizeof(guest))) return 3u;
    if ((uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX] != 0u) return 1u;
    unsigned adrive;
    char arel[DOS_MAX_GUEST_PATH];
    error = dos_drive_path(session, guest, &adrive, arel, sizeof(arel));
    if (error != 0u) return error;
    xxemul_fat *aimage = dos_drive_image(session, adrive);
    if (aimage) {
        uint16_t attr = 0u;
        uint16_t ferr = xxemul_fat_get_attributes(aimage, arel, &attr);
        if (ferr) return dos_fat_error(ferr);
        emulator->x86.gpr[XXEMUL_X86_RCX] = (emulator->x86.gpr[XXEMUL_X86_RCX] & ~UINT64_C(0xffff)) | attr;
        dos_result(emulator, 0u, 0);
        return 0u;
    }
    if (xxemul_host_resolve_dos(session->drives[adrive].root, arel, host, sizeof(host), XXEMUL_HOST_RESOLVE_ENTRY)) error = 3u;
    else if (!dos_metadata(session, host, &metadata)) error = 5u;
    if (error) {
        if (adrive != DOS_WORKDIR_DRIVE || !dos_same_name(arel, DOS_SHELL_PATH + 3)) return error;
        metadata.attributes = 0x20u; /* the built-in COMMAND.COM: programs look for it before EXEC */
    }
    emulator->x86.gpr[XXEMUL_X86_RCX] = (emulator->x86.gpr[XXEMUL_X86_RCX] & ~UINT64_C(0xffff)) | metadata.attributes;
    dos_result(emulator, 0u, 0);
    return 0u;
}

static uint16_t dos_delete_file(xxemul *emulator, dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH];
    char host[DOS_MAX_PATH];
    uint16_t error;

    if (session == NULL || !dos_guest_name(emulator, guest, sizeof(guest))) {
        return 3u;
    }
    unsigned ddrive;
    char drel[DOS_MAX_GUEST_PATH];
    error = dos_drive_path(session, guest, &ddrive, drel, sizeof(drel));
    if (error != 0u) {
        return error;
    }
    xxemul_fat *dimage = dos_drive_image(session, ddrive);
    if (dimage) {
        uint16_t ferr = xxemul_fat_unlink(dimage, drel);
        if (ferr) return dos_fat_error(ferr);
        dos_result(emulator, 0u, 0);
        return 0u;
    }
    error = xxemul_host_resolve_dos(session->drives[ddrive].root, drel, host, sizeof(host), 0);
    if (error != 0u) {
        /* Propagate the resolver's DOS code (2 = file not found, 3 = path not
         * found, 5 = access/special) instead of collapsing everything to 3. */
        return error;
    }
    if (xxemul_host_file_remove(host) != 0) {
        return errno == ENOENT ? 2u : 5u;
    }
    dos_forget_temp_attributes(session, host);
    dos_result(emulator, 0u, 0);
    return 0u;
}

/* Expand the DOS 8.3 wildcard fields, including '?' matching padded spaces.
 * A bare '*' is the traditional '*.*'; names requiring synthesized LFN aliases
 * are deliberately excluded from this short-name service. */
static int dos_search_compare(const void *a, const void *b)
{
    return strcmp((const char *)a + 0x1eu, (const char *)b + 0x1eu);
}

static uint16_t dos_search_add(const dos_session *session, dos_search *search, const char *directory, const char *name, const uint8_t pattern[11], uint16_t attributes)
{
    uint8_t fields[11], record[43] = {0};
    dos_file_metadata metadata;
    char host[DOS_MAX_PATH];
    uint8_t(*grown)[43];
    size_t i;
#if defined(_WIN32)
    char guest_name[MAX_PATH];
    if (!xxemul_host_dos_filename(guest_name, sizeof(guest_name), name)) return 0u;
    const char *entry_name = guest_name;
#else
    const char *entry_name = name;
#endif
    if (!xxemul_host_dos_short_pattern(entry_name, fields, 0)) return 0u;
    for (i = 0; i < 11u; ++i)
        if (pattern[i] != '?' && pattern[i] != fields[i]) return 0u;
    if (snprintf(host, sizeof(host), "%s/%s", directory, name) >= (int)sizeof(host)) return 0u;
    if (xxemul_host_path_kind(host) <= 0 || !dos_metadata(session, host, &metadata)) return 0u;
    /* A broad mask such as 00FFh includes normal files. Only a volume-only
     * search (ignoring readonly/archive/device bits) excludes them. */
    if ((metadata.attributes & (2u | 4u | 0x10u) & ~attributes) != 0u || (((attributes & 0xffu) & ~(1u | 0x20u | 0x40u)) == 8u)) return 0u;
    if (search->count == DOS_MAX_SEARCH_RESULTS) return 8u;
    grown = (uint8_t(*)[43])realloc(search->records, (search->count + 1u) * sizeof(record));
    if (!grown) return 8u;
    search->records = grown;
    record[0x15u] = (uint8_t)metadata.attributes;
    xxemul_dos_write_word(record + 0x16u, metadata.time);
    xxemul_dos_write_word(record + 0x18u, metadata.date);
    for (i = 0; i < 4u; ++i) record[0x1au + i] = (uint8_t)(metadata.size >> (8u * i));
    for (i = 0; entry_name[i]; ++i) record[0x1eu + i] = (uint8_t)toupper((unsigned char)entry_name[i]);
    memcpy(search->records[search->count++], record, sizeof(record));
    return 0u;
}

/* The FAT-image counterpart of dos_search_add: build a find record straight
 * from a FAT directory entry, applying the same 8.3 pattern and attribute mask. */
static uint16_t dos_search_add_fat(dos_search *search, const xxemul_fat_entry *entry,
                                   const uint8_t pattern[11], uint16_t attributes)
{
    uint8_t fields[11], record[43] = {0};
    uint8_t(*grown)[43];
    size_t i;
    if (!xxemul_host_dos_short_pattern(entry->name, fields, 0)) return 0u;
    for (i = 0; i < 11u; ++i)
        if (pattern[i] != '?' && pattern[i] != fields[i]) return 0u;
    if ((entry->attributes & (2u | 4u | 0x10u) & ~attributes) != 0u ||
        (((attributes & 0xffu) & ~(1u | 0x20u | 0x40u)) == 8u)) return 0u;
    if (search->count == DOS_MAX_SEARCH_RESULTS) return 8u;
    grown = (uint8_t(*)[43])realloc(search->records, (search->count + 1u) * sizeof(record));
    if (!grown) return 8u;
    search->records = grown;
    record[0x15u] = (uint8_t)entry->attributes;
    xxemul_dos_write_word(record + 0x16u, entry->dos_time);
    xxemul_dos_write_word(record + 0x18u, entry->dos_date);
    for (i = 0; i < 4u; ++i) record[0x1au + i] = (uint8_t)(entry->size >> (8u * i));
    for (i = 0; entry->name[i]; ++i) record[0x1eu + i] = (uint8_t)toupper((unsigned char)entry->name[i]);
    memcpy(search->records[search->count++], record, sizeof(record));
    return 0u;
}

static uint32_t dos_dta_linear(xxemul *emulator, uint16_t offset)
{
    return emulator->dos_dta_selector ? xxemul_dos_guest_address(emulator, emulator->dos_dta_segment, offset)
                                      : xxemul_dos_linear(emulator->dos_dta_segment, offset);
}

static uint16_t dos_find_next(xxemul *emulator, dos_session *session)
{
    uint32_t dta = dos_dta_linear(emulator, emulator->dos_dta_offset);
    dos_search *search;
    if (!session) return 18u;
    for (search = session->searches; search; search = search->next)
        if (search->dta == dta) break;
    if (!search || search->next_record >= search->count) return 18u;
    if (xxemul_write_memory(emulator, dta, search->records[search->next_record], 43u) != XXEMUL_STATUS_OK) return 5u;
    ++search->next_record;
    dos_result(emulator, 0u, 0);
    return 0u;
}

static uint16_t dos_find_first(xxemul *emulator, dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH], directory[DOS_MAX_PATH], *name, *cursor;
    uint8_t pattern[11];
    uint16_t error = 0u, attributes = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint32_t dta = dos_dta_linear(emulator, emulator->dos_dta_offset);
    dos_search *search, **link;
    unsigned searches = 0u;
    if (!session || !dos_guest_name(emulator, guest, sizeof(guest))) return 3u;
    for (link = &session->searches; *link;) {
        if ((*link)->dta == dta) {
            search = *link;
            *link = search->next;
            free(search->records);
            free(search);
        } else {
            ++searches;
            link = &(*link)->next;
        }
    }
    if (searches >= DOS_MAX_SEARCHES) return 8u;
    name = guest;
    for (cursor = guest; *cursor; ++cursor)
        if (*cursor == '/' || *cursor == '\\' || *cursor == ':') name = cursor + 1;
    if (!xxemul_host_dos_short_pattern(name, pattern, 1)) return 3u;
    char reldir[DOS_MAX_GUEST_PATH];
    unsigned fdrive;
    if (name == guest) error = dos_drive_path(session, "", &fdrive, reldir, sizeof(reldir));
    else {
        *name = '\0';
        error = dos_drive_path(session, guest, &fdrive, reldir, sizeof(reldir));
    }
    if (error) return error;
    xxemul_fat *fimage = dos_drive_image(session, fdrive);
    search = (dos_search *)calloc(1u, sizeof(*search));
    if (!search) return 8u;
    search->dta = dta;
    if (fimage) {
        /* Enumerate the image directory through the FAT driver. */
        xxemul_fat_dir *fdir = NULL;
        uint16_t ferr = xxemul_fat_opendir(fimage, reldir, &fdir);
        if (ferr) error = dos_fat_error(ferr);
        else {
            xxemul_fat_entry fentry;
            while (!error && xxemul_fat_readdir(fdir, &fentry) == XXEMUL_FAT_OK)
                error = dos_search_add_fat(search, &fentry, pattern, attributes);
            xxemul_fat_closedir(fdir);
        }
    } else if ((error = xxemul_host_resolve_dos(session->drives[fdrive].root, reldir, directory, sizeof(directory), 2)) == 0u) {
#if defined(_WIN32)
        {
            WIN32_FIND_DATAW data;
            HANDLE handle;
            char wildcard[DOS_MAX_PATH];
            if (snprintf(wildcard, sizeof(wildcard), "%s/*", directory) >= (int)sizeof(wildcard)) error = 3u;
            else {
                wchar_t buffer[MAX_PATH];
                wchar_t *wide = xxemul_host_native_path(wildcard, buffer, MAX_PATH);
                if (!wide) { free(search); return 3u; }
                handle = FindFirstFileW(wide, &data);
                if (wide != buffer) free(wide);
                if (handle == INVALID_HANDLE_VALUE) error = 18u;
                else {
                    do {
                        char name_utf8[4u * MAX_PATH];
                        if (data.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) continue;
                        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data.cFileName, -1, name_utf8, sizeof(name_utf8), NULL, NULL)) continue;
                        error = dos_search_add(session, search, directory, name_utf8, pattern, attributes);
                    } while (!error && FindNextFileW(handle, &data));
                    FindClose(handle);
                }
            }
        }
#else
        {
            DIR *handle = opendir(directory);
            struct dirent *entry;
            if (!handle) error = 3u;
            else {
                while (!error && (entry = readdir(handle)) != NULL) error = dos_search_add(session, search, directory, entry->d_name, pattern, attributes);
                closedir(handle);
            }
        }
#endif
    }
    if (!error && !search->count) error = 18u;
    if (error) {
        free(search->records);
        free(search);
        return error;
    }
    qsort(search->records, search->count, sizeof(search->records[0]), dos_search_compare);
    search->next = session->searches;
    session->searches = search;
    return dos_find_next(emulator, session);
}

static uint16_t dos_rename_file(xxemul *emulator, dos_session *session)
{
    char source[DOS_MAX_GUEST_PATH], destination[DOS_MAX_GUEST_PATH];
    char old_path[DOS_MAX_PATH], new_path[DOS_MAX_PATH];
    char *replacements[DOS_MAX_PROCESS_DEPTH + 1u][DOS_MAX_HANDLES] = {{0}};
    dos_handle *tables[DOS_MAX_PROCESS_DEPTH + 1u];
    uint16_t error;
    size_t i, level;
    unsigned source_drive, destination_drive;
    if (!session || !dos_guest_name(emulator, source, sizeof(source)) ||
        !dos_guest_name_segment(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI], destination, sizeof(destination)))
        return 3u;
    {
        /* A mounted FAT image renames through the FAT driver. */
        unsigned sdrv, ddrv;
        char srel[DOS_MAX_GUEST_PATH], drel[DOS_MAX_GUEST_PATH];
        if (!dos_drive_path(session, source, &sdrv, srel, sizeof(srel)) &&
            !dos_drive_path(session, destination, &ddrv, drel, sizeof(drel)) &&
            dos_drive_image(session, sdrv)) {
            if (sdrv != ddrv) return 17u;
            uint16_t ferr = xxemul_fat_rename(dos_drive_image(session, sdrv), srel, drel);
            if (ferr) return dos_fat_error(ferr);
            dos_result(emulator, 0u, 0);
            return 0u;
        }
    }
    error = dos_resolve_drive(session, source, old_path, sizeof(old_path), 0, &source_drive);
    if (error) return error;
    error = dos_resolve_drive(session, destination, new_path, sizeof(new_path), 1, &destination_drive);
    if (error) return error;
    if (source_drive != destination_drive) return 17u;
    if (xxemul_host_path_kind(new_path) != 0) return 5u;
    tables[0] = session->handles;
    for (level = 0; level < session->depth; ++level) tables[level + 1u] = session->parents[level].handles;
    for (level = 0; level <= session->depth && !error; ++level)
        for (i = 0u; i < DOS_MAX_HANDLES; ++i)
            if (tables[level][i].host_path && !strcmp(tables[level][i].host_path, old_path)) {
                replacements[level][i] = (char *)malloc(strlen(new_path) + 1u);
                if (!replacements[level][i]) {
                    error = 8u;
                    break;
                }
                strcpy(replacements[level][i], new_path);
            }
    if (!error && xxemul_host_file_rename(old_path, new_path) != 0) error = errno == ENOENT ? 2u : 5u;
    if (!error) {
        dos_temp_attributes *entry;
        for (entry = session->temp_attributes; entry; entry = entry->next)
            if (!strcmp(entry->path, old_path)) strcpy(entry->path, new_path);
    }
    for (level = 0; level <= session->depth; ++level)
        for (i = 0u; i < DOS_MAX_HANDLES; ++i)
            if (replacements[level][i]) {
                if (!error) {
                    free(tables[level][i].host_path);
                    tables[level][i].host_path = replacements[level][i];
                    dos_sft_fill(emulator, session, tables[level][i].sft);
                } else free(replacements[level][i]);
            }
    if (!error) dos_result(emulator, 0u, 0);
    return error;
}

/* Echo a character-device write to the stdout stream when the matching
 * --printer (parallel) / --serial (serial) echo flag is set. The bytes come
 * from the guest DS:DX buffer, CX long, exactly as for a handle write; nothing
 * happens unless the flag is on, so the default is byte-for-byte unchanged. */
void xxemul_dos_echo_device_write(xxemul *emulator, int serial_device)
{
    uint16_t count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t index;

    /* Parallel output can be captured to a file even when stdout echo is off;
     * serial output still gates on the serial echo flag. */
    if (serial_device) { if (!emulator->echo_serial) return; }
    else if (!emulator->echo_parallel && emulator->dos_printer_file == NULL) return;
    for (index = 0u; index < count; ++index) {
        uint8_t byte = emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + index))];
        if (serial_device) xxemul_emit_output(emulator, 1, &byte, 1u);
        else xxemul_dos_printer_byte(emulator, byte);
    }
}

static uint16_t dos_transfer(xxemul *emulator, dos_session *session, int writing)
{
    uint16_t handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    xx_io_device *device;
    uint8_t *buffer;
    ssize_t transferred;
    size_t index;

    if (session == NULL || handle >= DOS_MAX_HANDLES || session->handles[handle].device == NULL) {
        return 6u;
    }
    if ((writing && session->handles[handle].access == 0u) || (!writing && session->handles[handle].access == 1u)) {
        return 5u;
    }
    if (!session->handles[handle].host_path) {
        if (writing && session->handles[handle].device_info == DOS_PRINTER_DEVICE_INFO)
            xxemul_dos_echo_device_write(emulator, 0 /* parallel */);
        dos_result(emulator, writing ? count : 0u, 0);
        return 0u;
    }
    if (count == 0u) {
        if (writing) {
            int64_t current = xx_io_tell(session->handles[handle].device);
            if (current < 0 || current > DOS_MAX_FILE_SIZE || xx_io_resize(session->handles[handle].device, current) != 0) return 5u;
            dos_sft_update(emulator, session, handle);
        }
        dos_result(emulator, 0u, 0);
        return 0u;
    }
    device = session->handles[handle].device;
    if (writing) {
        int64_t current = xx_io_tell(device);
        if (current < 0 || current > DOS_MAX_FILE_SIZE || count > DOS_MAX_FILE_SIZE - (uint64_t)current) {
            return 0x27u;
        }
    }
    buffer = (uint8_t *)malloc(count);
    if (buffer == NULL) {
        return 8u;
    }
    if (writing) {
        for (index = 0u; index < count; ++index) {
            buffer[index] = emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + index))];
        }
        transferred = xx_io_write(device, buffer, count);
    } else {
        transferred = xx_io_read(device, buffer, count);
        if (transferred > 0) {
            for (index = 0u; index < (size_t)transferred; ++index) {
                emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + index))] = buffer[index];
            }
        }
    }
    free(buffer);
    if (transferred < 0 || transferred > count) {
        return 5u;
    }
    dos_sft_update(emulator, session, handle);
    dos_result(emulator, (uint16_t)transferred, 0);
    return 0u;
}

static uint16_t dos_seek(xxemul *emulator, dos_session *session)
{
    uint16_t handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint8_t origin = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    uint32_t raw = ((uint32_t)(uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX] << 16) | (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    int64_t offset = (int32_t)raw;
    int64_t position;
    xx_io_device *device;

    if (session != NULL && handle < DOS_MAX_HANDLES && session->handles[handle].standard) {
        /* A character device has no position. */
        if (origin > 2u) return 1u;
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 0u);
        dos_result(emulator, 0u, 0);
        return 0u;
    }
    if (session == NULL || handle >= DOS_MAX_HANDLES || session->handles[handle].device == NULL) {
        return 6u;
    }
    if (origin > 2u) {
        return 1u;
    }
    if (!session->handles[handle].host_path) {
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 0u);
        dos_result(emulator, 0u, 0);
        return 0u;
    }
    device = session->handles[handle].device;
    if (xx_io_seek64(device, offset, origin == 0u ? SEEK_SET : origin == 1u ? SEEK_CUR : SEEK_END) != 0) {
        return 1u;
    }
    position = xx_io_tell(device);
    if (position < 0 || position > UINT32_MAX) {
        return 1u;
    }
    dos_sft_update(emulator, session, handle);
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, (uint16_t)(position >> 16));
    dos_result(emulator, (uint16_t)position, 0);
    return 0u;
}

static int dos_tail(uint8_t tail[128], uint16_t fcb_offsets[2], size_t argc, const char *const *argv)
{
    size_t length = 0u;
    size_t argument;

    memset(tail, 0, 128u);
    for (argument = 0u; argument < argc; ++argument) {
        char native_value[127];
        const char *value = argv[argument];
        size_t index;
        size_t count;
        int quote;

        if (value == NULL) {
            return 0;
        }
        if (xxemul_host_dos_filename(native_value, sizeof(native_value), value)) value = native_value;
        count = strlen(value);
        /* Preserve an empty argument as a quoted pair in the PSP. */
        quote = !count || strpbrk(value, " \t") != NULL;
        if (count > 126u - length || strpbrk(value, "\r\n\"") != NULL || length + 1u + count + (quote ? 2u : 0u) > 126u) {
            return 0;
        }
        tail[++length] = ' ';
        if (argument < 2u) fcb_offsets[argument] = (uint16_t)(0x81u + length);
        if (quote) {
            tail[++length] = '"';
        }
        for (index = 0u; index < count; ++index) {
            tail[++length] = (uint8_t)value[index];
        }
        if (quote) {
            tail[++length] = '"';
        }
    }
    tail[0] = (uint8_t)length;
    tail[length + 1u] = 0x0du;
    for (argument = argc; argument < 2u; ++argument)
        fcb_offsets[argument] = (uint16_t)(0x81u + length);
    return 1;
}

static const char *dos_program_basename(const char *program_path)
{
    const char *base = program_path;
    for (const char *cursor = program_path; *cursor; ++cursor) {
#if defined(_WIN32)
        if (dos_path_separator(*cursor)) base = cursor + 1;
#else
        if (*cursor == '/') base = cursor + 1;
#endif
    }
#if defined(_WIN32)
    if (base == program_path && program_path[0] && program_path[1] == ':' &&
        dos_drive_index((unsigned char)program_path[0]) < DOS_DRIVE_COUNT) base += 2;
#endif
    return base;
}

static const char *dos_initial_program_name(const char *root, const char *program_path, char relative[DOS_MAX_GUEST_PATH], int *inside)
{
    char parent[DOS_MAX_PATH], absolute[DOS_MAX_PATH], candidate[DOS_MAX_PATH];
    const char *base = dos_program_basename(program_path);
    size_t parent_length = (size_t)(base - program_path);

    if (parent_length && parent_length < sizeof(parent)) {
        memcpy(parent, program_path, parent_length);
        parent[parent_length] = '\0';
        if (xxemul_host_root_path(absolute, sizeof(absolute), parent)) {
            const char *cursor = xxemul_host_path_relative(root, absolute);
            if (cursor) {
                /* A guest name may fall back to its basename, but the host
                 * program still belongs to this drive when its parent is inside. */
                if (inside) *inside = 1;
                parent_length = strlen(cursor);
                while (parent_length && dos_path_separator(cursor[parent_length - 1u])) --parent_length;
                if (parent_length) {
                    int written = snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)parent_length, cursor, base);
                    if (written >= 0 && (size_t)written < sizeof(candidate) &&
                        xxemul_host_dos_filename(relative, DOS_MAX_GUEST_PATH, candidate) &&
                        strlen(relative) < DOS_MAX_GUEST_PATH - 3u) return relative;
                }
            }
        }
    }
    return xxemul_host_dos_filename(relative, DOS_MAX_GUEST_PATH, base) ? relative : base;
}

static int dos_environment(uint8_t environment[DOS_INITIAL_ENV_SIZE], const char *guest_exe_name)
{
    /* The strings, the empty string that ends them, the count of one and the drive of the program. */
    static const char strings[] = "PATH=C:\\\0COMSPEC=" DOS_SHELL_PATH "\0\0\1\0C:\\";
    size_t length = strlen(guest_exe_name);
    size_t index;

    if (length == 0u || length >= DOS_MAX_GUEST_PATH - 3u) return 0;
    memset(environment, 0, DOS_INITIAL_ENV_SIZE);
    memcpy(environment, strings, sizeof(strings) - 1u);
    environment += sizeof(strings) - 1u;
    for (index = 0u; index < length; ++index) {
        unsigned char c = (unsigned char)guest_exe_name[index];
        if (c < 32u || c == ':') {
            return 0;
        }
        environment[index] = c == '/' ? '\\' : (uint8_t)toupper(c);
    }
    return 1;
}

/* Replace the program path that follows the environment strings with letter:\name. */
static int dos_rename_program(xxemul *emulator, char letter, const char *name)
{
    const uint8_t *psp = emulator->region_data + xxemul_dos_linear(emulator->psp_segment, 0u);
    uint8_t *environment = emulator->region_data + DOS_INITIAL_ENV_ADDRESS;
    size_t read = 0u, length = strlen(name), index;
    if (dos_word(psp + 0x2cu) != DOS_INITIAL_ENV_ADDRESS / 16u || length == 0u || length >= DOS_MAX_GUEST_PATH - 3u) return 0;
    while (read < DOS_INITIAL_ENV_SIZE && environment[read]) {
        const uint8_t *end = memchr(environment + read, 0, DOS_INITIAL_ENV_SIZE - read);
        if (!end) return 0;
        read = (size_t)(end - environment) + 1u;
    }
    if (read + 3u + 3u + length + 1u > DOS_INITIAL_ENV_SIZE || environment[read + 1u] != 1u || environment[read + 2u] != 0u) return 0;
    for (index = 0u; index < length; ++index)
        if ((unsigned char)name[index] < 32u || name[index] == ':') return 0;
    environment[read + 3u] = (uint8_t)toupper((unsigned char)letter);
    environment[read + 4u] = ':';
    environment[read + 5u] = '\\';
    for (index = 0u; index < length; ++index) environment[read + 6u + index] = name[index] == '/' ? '\\' : (uint8_t)toupper((unsigned char)name[index]);
    memset(environment + read + 6u + length, 0, DOS_INITIAL_ENV_SIZE - (read + 6u + length));
    return 1;
}

static const char *dos_program_directory(const char *program_path, char directory[DOS_MAX_PATH])
{
    const char *base = dos_program_basename(program_path);
    size_t length = (size_t)(base - program_path);
    if (!length) return ".";
    if (length >= DOS_MAX_PATH) return NULL;
    memcpy(directory, program_path, length);
    directory[length] = '\0';
    return directory;
}

xxemul_status xxemul_dos_files_start(xxemul *emulator, const char *workdir, const char *program_path, size_t argc, const char *const *argv)
{
    uint16_t fcb_offsets[2];
    dos_session *session;
    uint8_t tail[128];
    uint8_t environment[DOS_INITIAL_ENV_SIZE];
    uint8_t *psp;
    char relative[DOS_MAX_GUEST_PATH];
    char directory[DOS_MAX_PATH];

    if (emulator == NULL || !emulator->dos_mode || program_path == NULL || (argc != 0u && argv == NULL)) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (!workdir || !*workdir) workdir = dos_program_directory(program_path, directory);
    if (!workdir) return XXEMUL_STATUS_INVALID_ARGUMENT;
    session = (dos_session *)calloc(1u, sizeof(*session));
    if (session == NULL) {
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    session->current_drive = DOS_WORKDIR_DRIVE;
    char *root = session->drives[DOS_WORKDIR_DRIVE].root;
    if (!xxemul_host_root_path(root, DOS_MAX_PATH, workdir)) {
        free(session);
        return XXEMUL_STATUS_IO_ERROR;
    }
    {
        int inside = 0;
        const char *name = dos_initial_program_name(root, program_path, relative, &inside);
        if (!dos_environment(environment, name) || !dos_tail(tail, fcb_offsets, argc, argv) || strlen(program_path) >= DOS_MAX_PATH) {
            free(session);
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        }
        memcpy(session->program_host, program_path, strlen(program_path) + 1u);
        session->program_on_drive = (uint8_t)inside;
    }
    emulator->dos_program_renamable = 1;
    xxemul_dos_files_stop(emulator);
    psp = emulator->region_data + xxemul_dos_linear(emulator->psp_segment, 0u);
    session->emulator = emulator;
    session->process_psp = emulator->psp_segment;
    dos_standard_handles(session->handles);
    dos_kernel_initialize(emulator, session);
    {
        uint8_t *mcb = emulator->region_data + DOS_INITIAL_ENV_ADDRESS - 16u;
        /* DOS extenders read the preceding MCB to size the environment copy.
         * The reserved environment sits outside the conventional arena. */
        memset(mcb, 0, 16u);
        mcb[0] = 'Z';
        xxemul_dos_write_word(mcb + 1u, emulator->psp_segment);
        xxemul_dos_write_word(mcb + 3u, DOS_INITIAL_ENV_SIZE / 16u);
    }
    memcpy(emulator->region_data + DOS_INITIAL_ENV_ADDRESS, environment, sizeof(environment));
    memcpy(psp + 0x80u, tail, sizeof(tail));
    xxemul_dos_init_default_fcbs(emulator, fcb_offsets);
    xxemul_dos_write_word(psp + 0x2cu, DOS_INITIAL_ENV_ADDRESS / 16u);
    dos_lock();
    session->next = dos_sessions;
    dos_sessions = session;
    dos_unlock();
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_files_mount(xxemul *emulator, char letter, const char *host_directory)
{
    char root[DOS_MAX_PATH];
    unsigned drive = dos_drive_index((unsigned char)letter);
    if (drive <= DOS_WORKDIR_DRIVE || drive >= DOS_DRIVE_COUNT || !xxemul_host_root_path(root, sizeof(root), host_directory))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    dos_lock();
    dos_session *session = dos_find(emulator);
    if (!session || !session->drives[DOS_WORKDIR_DRIVE].root[0] || dos_drive_mounted(session, drive)) {
        dos_unlock();
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    memcpy(session->drives[drive].root, root, strlen(root) + 1u);
    if (emulator->dos_program_renamable && !session->depth && !session->program_on_drive) {
        char relative[DOS_MAX_GUEST_PATH];
        int inside = 0;
        const char *name = dos_initial_program_name(root, session->program_host, relative, &inside);
        if (inside && dos_rename_program(emulator, (char)('A' + drive), name)) session->program_on_drive = 1u;
    }
    dos_unlock();
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_files_mount_image(xxemul *emulator, char letter, const char *image_path, int writable)
{
    unsigned drive = dos_drive_index((unsigned char)letter);
    if (drive >= DOS_DRIVE_COUNT || !image_path || !image_path[0] || strlen(image_path) >= DOS_MAX_PATH) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xx_io_device *io = xxemul_host_file_open(image_path, writable ? "r+b" : "rb");
    if (!io) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_fat *image = xxemul_fat_open(io, writable);
    if (!image) { xx_io_close(io); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    dos_lock();
    dos_session *session = dos_find(emulator);
    if (!session || dos_drive_mounted(session, drive)) {
        dos_unlock();
        xxemul_fat_close(image); /* also closes io */
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    session->drives[drive].image = image;
    session->drives[drive].image_writable = writable ? 1u : 0u;
    memcpy(session->drives[drive].image_path, image_path, strlen(image_path) + 1u);
    dos_unlock();
    return XXEMUL_STATUS_OK;
}

uint16_t xxemul_dos_files_truename(xxemul *emulator, const char *guest, char *result, size_t capacity, size_t *result_size)
{
    unsigned drive;
    uint16_t error;
    if (!guest[0] || (guest[1] == ':' && !guest[2])) return 2u;
    if (capacity < 4u) return 3u;
    dos_lock();
    error = dos_drive_path(dos_find(emulator), guest, &drive, result + 3u, capacity - 3u);
    dos_unlock();
    if (error) return 3u;
    result[0] = (char)('A' + drive);
    result[1] = ':';
    result[2] = '\\';
    size_t end = 3u;
    while (result[end]) {
        if (result[end] >= 'a' && result[end] <= 'z') result[end] -= 'a' - 'A';
        ++end;
    }
    *result_size = end + 1u;
    return 0u;
}

xxemul_status xxemul_dos_set_guest_environment(xxemul *emulator, const char *name, const char *value)
{
    const uint8_t *psp = emulator->region_data + xxemul_dos_linear(emulator->psp_segment, 0u);
    uint8_t *environment = emulator->region_data + DOS_INITIAL_ENV_ADDRESS;
    uint8_t updated[DOS_INITIAL_ENV_SIZE] = {0};
    size_t read = 0u, written = 0u;
    size_t name_length = strlen(name), value_length = strlen(value);
    const uint8_t *exe_end;
    size_t tail_length;

    if (dos_word(psp + 0x2cu) != DOS_INITIAL_ENV_ADDRESS / 16u ||
        name_length >= DOS_INITIAL_ENV_SIZE || value_length >= DOS_INITIAL_ENV_SIZE ||
        strpbrk(name, "\r\n") || strpbrk(value, "\r\n")) return XXEMUL_STATUS_INVALID_ARGUMENT;
    while (read < sizeof(updated) && environment[read]) {
        const uint8_t *end = memchr(environment + read, 0, sizeof(updated) - read);
        size_t length, matched = 0u;
        if (!end) return XXEMUL_STATUS_INVALID_ARGUMENT;
        length = (size_t)(end - environment) - read;
        while (matched < name_length && matched < length &&
               toupper(environment[read + matched]) == toupper((unsigned char)name[matched])) ++matched;
        if (matched != name_length || matched >= length || environment[read + matched] != '=') {
            memcpy(updated + written, environment + read, length + 1u);
            written += length + 1u;
        }
        read += length + 1u;
    }
    /* Extra NUL, one trailing string, and the ASCIIZ executable name. */
    if (read + 3u >= sizeof(updated) || environment[read + 1u] != 1u || environment[read + 2u] != 0u)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    exe_end = memchr(environment + read + 3u, 0, sizeof(updated) - read - 3u);
    if (!exe_end) return XXEMUL_STATUS_INVALID_ARGUMENT;
    tail_length = (size_t)(exe_end - (environment + read)) + 1u;
    if (written + name_length + value_length + 2u + tail_length > sizeof(updated)) return XXEMUL_STATUS_LIMIT_REACHED;

    for (size_t index = 0u; index < name_length; ++index) updated[written++] = (uint8_t)toupper((unsigned char)name[index]);
    updated[written++] = '=';
    memcpy(updated + written, value, value_length + 1u);
    written += value_length + 1u;
    memcpy(updated + written, environment + read, tail_length);
    memcpy(environment, updated, sizeof(updated));
    return XXEMUL_STATUS_OK;
}

/* -1 when the handle is not a standard device of the running process, else its system file 0..4. */
int xxemul_dos_files_standard(xxemul *emulator, uint16_t handle)
{
    dos_session *session;
    int result = -1;
    if (emulator == NULL) return -1;
    dos_lock();
    session = dos_find(emulator);
    if (session == NULL) result = handle <= 4u ? (int)handle : -1;
    else if (handle < DOS_MAX_HANDLES && handle < dos_jft_count(emulator) && session->handles[handle].standard)
        result = session->handles[handle].standard - 1;
    dos_unlock();
    return result;
}

/* Release a session that is no longer in dos_sessions: close every open file of
 * every process level, then the mounted images. A nonzero keep_images[drive]
 * leaves that drive's image open: it now belongs to another session (save-state). */
static void dos_session_destroy(dos_session *session, const uint8_t *keep_images)
{
    size_t index;

    dos_close_fcb_files(session, 0u);
    for (;;) {
        for (index = 0u; index < DOS_MAX_HANDLES; ++index) dos_drop_handle(session, (unsigned)index);
        if (!session->depth) break;
        --session->depth;
        free(session->suspended[session->depth]);
        memcpy(session->handles, session->parents[session->depth].handles, sizeof(session->handles));
        while (session->parents[session->depth].searches) {
            dos_search *search = session->parents[session->depth].searches;
            session->parents[session->depth].searches = search->next;
            free(search->records);
            free(search);
        }
    }
    while (session->searches) {
        dos_search *search = session->searches;
        session->searches = search->next;
        free(search->records);
        free(search);
    }
    while (session->temp_attributes) {
        dos_temp_attributes *entry = session->temp_attributes;
        session->temp_attributes = entry->next;
        free(entry);
    }
    for (index = 0u; index < DOS_DRIVE_COUNT; ++index) {
        if (session->drives[index].image && !(keep_images && keep_images[index])) {
            xxemul_fat_close(session->drives[index].image);
        }
        session->drives[index].image = NULL;
    }
    free(session);
}

void xxemul_dos_files_stop(xxemul *emulator)
{
    dos_session **link;
    dos_session *session = NULL;

    dos_lock();
    for (link = &dos_sessions; *link != NULL; link = &(*link)->next) {
        if ((*link)->emulator == emulator) {
            session = *link;
            *link = session->next;
            break;
        }
    }
    dos_unlock();
    if (session == NULL) {
        return;
    }
    dos_session_destroy(session, NULL);
}

xxemul_status xxemul_dos_buffered_input(xxemul *emulator)
{
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint32_t address = xxemul_dos_guest_address(emulator, segment, offset);
    uint8_t maximum = emulator->region_data[address];
    dos_session *session;
    if (!maximum) return XXEMUL_STATUS_OK;
    dos_lock();
    session = dos_find_or_create(emulator);
    if (!session) {
        dos_unlock();
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    if (!session->input_pending || session->input_buffer != address) {
        session->input_buffer = address;
        session->input_count = 0u;
        session->input_pending = 1u;
        emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + 1u))] = 0u;
    }
    if (session->input_count >= maximum) session->input_count = (uint8_t)(maximum - 1u);
    while (emulator->key_count) {
        uint8_t character = (uint8_t)emulator->key_queue[emulator->key_head];
        emulator->key_head = (uint8_t)((emulator->key_head + 1u) % 32u);
        --emulator->key_count;
        if (character == 0u || character == 0xe0u || character == '\n') continue;
        if (character == '\r') {
            emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + 2u + session->input_count))] = '\r';
            session->input_pending = 0u;
            xxemul_video_putc(emulator, '\r');
            xxemul_video_putc(emulator, '\n');
            dos_unlock();
            return XXEMUL_STATUS_OK;
        }
        if (character == '\b') {
            if (session->input_count) {
                --session->input_count;
                xxemul_video_putc(emulator, '\b');
                xxemul_video_putc(emulator, ' ');
                xxemul_video_putc(emulator, '\b');
            }
        } else if (session->input_count + 1u < maximum) {
            emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + 2u + session->input_count++))] = character;
            xxemul_video_putc(emulator, character);
        } else xxemul_video_putc(emulator, '\a');
        emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + 1u))] = session->input_count;
    }
    dos_unlock();
    return XXEMUL_STATUS_INPUT_REQUIRED;
}

xxemul_status xxemul_dos_flush_input_begin(xxemul *emulator, uint8_t function)
{
    dos_session *session;
    uint16_t cs = emulator->x86.segment[XXEMUL_X86_CS], ip = (uint16_t)emulator->x86.ip;
    uint16_t ds = emulator->x86.segment[XXEMUL_X86_DS], dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    dos_lock();
    session = dos_find_or_create(emulator);
    if (!session) {
        dos_unlock();
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    if (!session->flush_pending || session->flush_function != function || session->flush_cs != cs || session->flush_ip != ip || session->flush_ds != ds ||
        session->flush_dx != dx) {
        emulator->key_head = emulator->key_count = 0u;
        emulator->dos_pending_scan = 0u;
        session->input_pending = 0u;
        session->flush_pending = 1u;
        session->flush_function = function;
        session->flush_cs = cs;
        session->flush_ip = ip;
        session->flush_ds = ds;
        session->flush_dx = dx;
    }
    dos_unlock();
    return XXEMUL_STATUS_OK;
}

void xxemul_dos_flush_input_end(xxemul *emulator, xxemul_status status)
{
    dos_session *session;
    if (status == XXEMUL_STATUS_INPUT_REQUIRED) return;
    dos_lock();
    session = dos_find(emulator);
    if (session) session->flush_pending = 0u;
    dos_unlock();
}

int xxemul_dos_files_list_of_lists(xxemul *emulator, uint16_t *segment, uint16_t *offset)
{
    if (emulator == NULL || !emulator->dos_mode || segment == NULL || offset == NULL) {
        return 0;
    }
    *segment = DOS_LOL_SEGMENT;
    *offset = DOS_LOL_OFFSET;
    return 1;
}

uint16_t xxemul_dos_files_allocation_strategy(xxemul *emulator)
{
    dos_session *session;
    uint16_t strategy;

    dos_lock();
    session = dos_find(emulator);
    strategy = session != NULL ? session->allocation_strategy : 0u;
    dos_unlock();
    return strategy;
}

int xxemul_dos_files_set_allocation_strategy(xxemul *emulator, uint16_t strategy)
{
    dos_session *session;
    int success = 0;

    if (strategy > 2u && (strategy < 0x40u || strategy > 0x42u) && (strategy < 0x80u || strategy > 0x82u)) {
        return 0;
    }
    dos_lock();
    session = dos_find(emulator);
    if (session != NULL) {
        session->allocation_strategy = strategy;
        success = 1;
    }
    dos_unlock();
    return success;
}

static unsigned dos_service_drive(const dos_session *session, uint8_t one_based_drive)
{
    if (one_based_drive) return one_based_drive - 1u;
    return session ? session->current_drive : DOS_WORKDIR_DRIVE;
}

int xxemul_dos_files_drive_space(xxemul *emulator, uint8_t one_based_drive, uint16_t *available, uint16_t *total)
{
    dos_lock();
    const dos_session *session = dos_find(emulator);
    unsigned drive = dos_service_drive(session, one_based_drive);
    int success = 0;
    if (session && dos_drive_mounted(session, drive)) {
        xxemul_fat *image = dos_drive_image(session, drive);
        if (image) {
            /* Report in the 4096-byte clusters the 0x36 handler advertises
             * (AX=8 sectors/cluster, CX=512 bytes/sector). */
            uint64_t free_bytes = 0u, total_bytes = 0u;
            if (xxemul_fat_space(image, &free_bytes, &total_bytes, NULL, NULL, NULL) == XXEMUL_FAT_OK) {
                uint64_t a = free_bytes / 4096u, t = total_bytes / 4096u;
                *available = a > 0xffffu ? 0xffffu : (uint16_t)a;
                *total = t > 0xffffu ? 0xffffu : (uint16_t)t;
                success = 1;
            }
        } else {
            success = xxemul_host_dos_drive_space(session->drives[drive].root, available, total);
        }
    }
    dos_unlock();
    return success;
}

typedef struct dos_child_image {
    uint8_t *bytes;
    size_t size, header, body, relocations, table;
    uint16_t minalloc, maxalloc, cs, ip, ss, sp;
    int mz;
} dos_child_image;

static uint16_t dos_word(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8u));
}

uint16_t xxemul_dos_files_mcb_head(const xxemul *emulator)
{
    uint16_t head = dos_word(emulator->region_data + ((uint32_t)DOS_LOL_SEGMENT << 4u) + DOS_LOL_OFFSET - 2u);
    return head >= 0x0813u && head < 0xa000u ? head : 0x0813u;
}

static void dos_real_read(xxemul *emulator, uint16_t segment, uint16_t offset, void *output, size_t size)
{
    uint8_t *p = (uint8_t *)output;
    size_t i;
    for (i = 0; i < size; ++i) p[i] = emulator->region_data[xxemul_dos_physical(emulator, segment, (uint16_t)(offset + i))];
}

static void dos_real_write(xxemul *emulator, uint16_t segment, uint16_t offset, const uint8_t *input, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        emulator->region_data[xxemul_dos_physical(emulator, segment, (uint16_t)(offset + i))] = input[i];
}

/* The same through a guest register's segment, which is a selector for a DPMI client in protected mode. */
static void dos_guest_read(xxemul *emulator, uint16_t segment, uint16_t offset, void *output, size_t size)
{
    uint8_t *p = (uint8_t *)output;
    for (size_t i = 0; i < size; ++i) p[i] = emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + i))];
}

static void dos_guest_write(xxemul *emulator, uint16_t segment, uint16_t offset, const uint8_t *input, size_t size)
{
    for (size_t i = 0; i < size; ++i) emulator->region_data[xxemul_dos_guest_address(emulator, segment, (uint16_t)(offset + i))] = input[i];
}

static void dos_dta_read(xxemul *emulator, uint16_t offset, void *output, size_t size)
{
    if (emulator->dos_dta_selector) dos_guest_read(emulator, emulator->dos_dta_segment, offset, output, size);
    else dos_real_read(emulator, emulator->dos_dta_segment, offset, output, size);
}

static void dos_dta_write(xxemul *emulator, uint16_t offset, const uint8_t *input, size_t size)
{
    if (emulator->dos_dta_selector) dos_guest_write(emulator, emulator->dos_dta_segment, offset, input, size);
    else dos_real_write(emulator, emulator->dos_dta_segment, offset, input, size);
}

static dos_fcb_file *dos_fcb_find(dos_session *session, const uint8_t *fcb)
{
    uint32_t token = (uint32_t)dos_word(fcb + DOS_FCB_TOKEN_OFFSET) | ((uint32_t)dos_word(fcb + DOS_FCB_TOKEN_OFFSET + 2u) << 16u);
    if (!token) return NULL;
    for (size_t index = 0; index < DOS_MAX_FCB_FILES; ++index) {
        dos_fcb_file *file = &session->fcb_files[index];
        if (file->device && file->token == token && file->process_depth == session->depth) return file;
    }
    return NULL;
}

static int dos_fcb_filename(const uint8_t *fcb, char *guest)
{
    size_t length = 0;
    if (fcb[0] > DOS_DRIVE_COUNT) return 0;
    if (fcb[0]) {
        guest[length++] = (char)('A' + fcb[0] - 1u);
        guest[length++] = ':';
    }
    const size_t prefix = length;
    for (size_t index = 1u; index < 12u; ++index) {
        uint8_t c = fcb[index];
        if (index == 9u) {
            if (length == prefix) return 0;
            if (c != ' ') guest[length++] = '.';
        }
        if (c == ' ') continue;
        if (c < ' ' || strchr("/\\:.*?<>|\"", c)) return 0;
        guest[length++] = (char)c;
    }
    guest[length] = '\0';
    return 1;
}

static void dos_fcb_set_file_size(uint8_t *fcb, uint32_t size)
{
    xxemul_dos_write_word(fcb + 16u, (uint16_t)size);
    xxemul_dos_write_word(fcb + 18u, (uint16_t)(size >> 16u));
}

static uint8_t dos_fcb_open(dos_session *session, uint8_t *fcb, int creating)
{
    char guest[15], host[DOS_MAX_PATH];
    dos_file_metadata metadata;
    dos_fcb_file *file = dos_fcb_find(session, fcb);
    xx_io_device *device;
    unsigned drive;
    if (!dos_fcb_filename(fcb, guest) || dos_resolve_drive(session, guest, host, sizeof(host), creating, &drive)) return 0xffu;
    if (!creating && (!dos_metadata(session, host, &metadata) || (metadata.attributes & 0x10u))) return 0xffu;
    if (!file) {
        size_t index;
        for (index = 0; index < DOS_MAX_FCB_FILES && session->fcb_files[index].device; ++index) {}
        if (index == DOS_MAX_FCB_FILES) return 0xffu;
        file = &session->fcb_files[index];
    }
    device = xxemul_host_file_open(host, creating ? "w+b" : "r+b");
    if (!device && !creating) device = xxemul_host_file_open(host, "rb");
    if (!device) return 0xffu;
    if (creating) {
        dos_forget_temp_attributes(session, host);
        if (!dos_metadata(session, host, &metadata)) memset(&metadata, 0, sizeof(metadata));
    }
    if (file->device) xx_io_close(file->device);
    file->device = device;
    memcpy(file->host_path, host, strlen(host) + 1u);
    if (++session->next_fcb_token == 0u) ++session->next_fcb_token;
    file->token = session->next_fcb_token;
    file->process_depth = session->depth;
    fcb[0] = (uint8_t)(drive + 1u);
    xxemul_dos_write_word(fcb + 12u, 0u);
    xxemul_dos_write_word(fcb + 14u, 128u);
    dos_fcb_set_file_size(fcb, (uint32_t)metadata.size);
    xxemul_dos_write_word(fcb + 20u, metadata.date);
    xxemul_dos_write_word(fcb + 22u, metadata.time);
    memset(fcb + DOS_FCB_TOKEN_OFFSET, 0, 8u);
    xxemul_dos_write_word(fcb + DOS_FCB_TOKEN_OFFSET, (uint16_t)file->token);
    xxemul_dos_write_word(fcb + DOS_FCB_TOKEN_OFFSET + 2u, (uint16_t)(file->token >> 16u));
    return 0u;
}

static uint8_t dos_fcb_delete(dos_session *session, const uint8_t *fcb)
{
    char guest[15], host[DOS_MAX_PATH];
    dos_file_metadata metadata;
    if (!dos_fcb_filename(fcb, guest) || dos_resolve(session, guest, host, sizeof(host), 0) ||
        !dos_metadata(session, host, &metadata) || (metadata.attributes & 0x11u) || xxemul_host_file_remove(host) != 0) return 0xffu;
    dos_forget_temp_attributes(session, host);
    return 0u;
}

static void dos_fcb_set_current_record(uint8_t *fcb, uint32_t record)
{
    xxemul_dos_write_word(fcb + 12u, (uint16_t)(record / 128u));
    fcb[32] = (uint8_t)(record % 128u);
}

static void dos_fcb_set_random_record(uint8_t *fcb, uint32_t record, uint32_t record_size)
{
    xxemul_dos_write_word(fcb + 33u, (uint16_t)record);
    fcb[35] = (uint8_t)(record >> 16u);
    if (record_size < 64u) fcb[36] = (uint8_t)(record >> 24u);
}

static uint8_t dos_fcb_transfer(xxemul *emulator, xx_io_device *file, uint8_t *fcb, uint8_t function)
{
    int block = function == 0x27u || function == 0x28u;
    int sequential = function == 0x14u || function == 0x15u;
    int writing = function == 0x15u || function == 0x22u || function == 0x28u;
    uint16_t offset = emulator->dos_dta_offset;
    uint16_t count = block ? (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX] : 1u;
    uint16_t record_size = dos_word(fcb + 14u);
    uint32_t wanted = (uint32_t)count * record_size;
    uint32_t record = (uint32_t)dos_word(fcb + 33u) | ((uint32_t)fcb[35] << 16u);
    int64_t position;
    uint8_t *buffer;
    ssize_t transferred;

    if (!count && !writing) return 0u;
    if (!record_size || wanted > 0x10000u - (unsigned)offset) return 2u;
    if (record_size < 64u) record |= (uint32_t)fcb[36] << 24u;
    if (sequential) record = (uint32_t)dos_word(fcb + 12u) * 128u + fcb[32];
    position = (int64_t)record * record_size;
    if (!block && !sequential) dos_fcb_set_current_record(fcb, record);
    if ((writing && (position > DOS_MAX_FILE_SIZE || wanted > DOS_MAX_FILE_SIZE - (uint64_t)position)) ||
        xx_io_seek64(file, position, SEEK_SET) != 0) {
        if (block) xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 0u);
        return 1u;
    }
    if (!count) {
        /* AH=28h with CX=0 sets the file length to the requested position. */
        if (xx_io_resize(file, position) != 0) return 1u;
        dos_fcb_set_file_size(fcb, (uint32_t)position);
        dos_fcb_set_current_record(fcb, record);
        return 0u;
    }
    buffer = (uint8_t *)calloc(wanted, 1u);
    if (!buffer) {
        if (block) xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, 0u);
        return 1u;
    }
    if (writing) {
        dos_dta_read(emulator, offset, buffer, wanted);
        transferred = xx_io_write(file, buffer, wanted);
        count = transferred > 0 ? (uint16_t)((uint32_t)transferred / record_size) : 0u;
        if (transferred > 0) {
            uint32_t end = (uint32_t)(position + transferred);
            uint32_t size = (uint32_t)dos_word(fcb + 16u) | ((uint32_t)dos_word(fcb + 18u) << 16u);
            if (end > size) dos_fcb_set_file_size(fcb, end);
        }
    } else {
        transferred = xx_io_read(file, buffer, wanted);
        count = transferred > 0 ? (uint16_t)(((uint32_t)transferred + record_size - 1u) / record_size) : 0u;
        dos_dta_write(emulator, offset, buffer, (uint32_t)count * record_size);
    }
    free(buffer);
    if (sequential && count) dos_fcb_set_current_record(fcb, record + 1u);
    if (block) {
        record += count;
        dos_fcb_set_current_record(fcb, record);
        dos_fcb_set_random_record(fcb, record, record_size);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, count);
    }
    if (transferred == (ssize_t)wanted) return 0u;
    return !writing && transferred > 0 && (uint32_t)transferred % record_size ? 3u : 1u;
}

/* FCB services return their status in AL and leave CF alone. */
static uint8_t dos_fcb_interrupt(xxemul *emulator, dos_session *session, uint8_t function)
{
    uint8_t fcb[DOS_FCB_SIZE];
    uint8_t result;
    uint8_t missing = function == 0x14u || function == 0x15u || function == 0x21u || function == 0x22u || function == 0x27u || function == 0x28u ? 1u : 0xffu;
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    if (!session) return missing;
    dos_guest_read(emulator, segment, offset, fcb, 1u);
    if (fcb[0] == 0xffu) offset = (uint16_t)(offset + 7u); /* Extended FCB header. */
    dos_guest_read(emulator, segment, offset, fcb, sizeof(fcb));
    if (function == 0x13u) return dos_fcb_delete(session, fcb);
    if (function == 0x23u) {
        /* File size in records, rounded up, goes to the random record field. */
        char guest[15], host[DOS_MAX_PATH];
        dos_file_metadata metadata;
        uint32_t record_size = dos_word(fcb + 14u), records;
        if (!dos_fcb_filename(fcb, guest) || dos_resolve(session, guest, host, sizeof(host), 0) || !dos_metadata(session, host, &metadata) ||
            (metadata.attributes & 0x10u)) return 0xffu;
        if (!record_size) record_size = 128u;
        records = (uint32_t)(((uint64_t)metadata.size + record_size - 1u) / record_size);
        dos_fcb_set_random_record(fcb, records, record_size);
        dos_guest_write(emulator, segment, offset, fcb, sizeof(fcb));
        return 0u;
    }
    if (function == 0x24u) {
        dos_fcb_set_random_record(fcb, (uint32_t)dos_word(fcb + 12u) * 128u + fcb[32], dos_word(fcb + 14u));
        dos_guest_write(emulator, segment, offset, fcb, sizeof(fcb));
        return 0u;
    }
    if (function == 0x0fu || function == 0x16u) {
        result = dos_fcb_open(session, fcb, function == 0x16u);
        if (result != 0u) return result;
    } else {
        dos_fcb_file *file = dos_fcb_find(session, fcb);
        if (!file) return missing;
        if (function == 0x10u) {
            result = xx_io_close(file->device) == 0 ? 0u : 0xffu;
            file->device = NULL;
            memset(fcb + DOS_FCB_TOKEN_OFFSET, 0, 4u);
        } else result = dos_fcb_transfer(emulator, file->device, fcb, function);
    }
    dos_guest_write(emulator, segment, offset, fcb, sizeof(fcb));
    return result;
}

static uint16_t dos_child_read(dos_session *session, const char *name, char *host, unsigned *drive,
                               dos_child_image *image, int overlay, int dos_rules)
{
    xx_io_device *file;
    int64_t size;
    size_t done = 0, i;
    xxemul_fat *volume;
    /* On a mounted disk image, host receives the path inside the image. */
    uint16_t error = dos_drive_path(session, name, drive, host, DOS_MAX_GUEST_PATH);
    if (error) return error;
    volume = dos_drive_image(session, *drive);
    if (volume) {
        xxemul_fat_file *fat_file = NULL;
        error = xxemul_fat_file_open(volume, host, XXEMUL_FAT_O_READ, &fat_file);
        if (error) return dos_fat_error(error);
        file = xxemul_fat_file_as_io(fat_file);
        if (!file) {
            xxemul_fat_file_close(fat_file);
            return 8u;
        }
    } else {
        error = dos_resolve_drive(session, name, host, DOS_MAX_PATH, 0, drive);
        if (error) return error;
        file = xxemul_host_file_open(host, "rb");
        if (!file) return errno == ENOENT ? 2u : 5u;
    }
    size = xx_io_size(file);
    if (size <= 0 || size > DOS_MAX_FILE_SIZE) {
        xx_io_close(file);
        return 11u;
    }
    image->bytes = (uint8_t *)malloc((size_t)size);
    if (!image->bytes) {
        xx_io_close(file);
        return 8u;
    }
    image->size = (size_t)size;
    while (done < image->size) {
        long count = xx_io_read(file, image->bytes + done, (long)(image->size - done));
        if (count <= 0) {
            error = 5u;
            break;
        }
        done += (size_t)count;
    }
    xx_io_close(file);
    if (error) return error;
    image->mz = image->size >= 2u && (dos_word(image->bytes) == 0x5a4du || dos_word(image->bytes) == 0x4d5au);
    if (!image->mz) {
        if (image->size >= 0xff00u) return 8u;
        image->body = image->size;
        return 0u;
    }
    if (image->size < 28u) return 11u;
    {
        const uint8_t *p = image->bytes;
        uint16_t pages = dos_word(p + 4u), last = dos_word(p + 2u);
        size_t declared, resident_end;
        if (!pages || (!overlay && dos_word(p + 26u))) return 11u;
        /* MS-DOS sizes the load from the page count alone and reads the bytes
         * the file has. A last-page count that is no page offset (some packers
         * leave other data there) or a file that ends inside its last page is
         * therefore no error. */
        if (last > 512u) last = 0u;
        declared = ((size_t)pages - 1u) * 512u + (last ? last : 512u);
        if (declared > image->size && image->size > ((size_t)pages - 1u) * 512u) declared = image->size;
        image->header = (size_t)dos_word(p + 8u) * 16u;
        image->relocations = dos_word(p + 6u);
        image->table = dos_word(p + 24u);
        if (image->header < 28u || image->header >= declared || declared > image->size ||
            (image->relocations && (image->table > image->header || image->relocations > (image->header - image->table) / 4u)))
            return 11u;
        /* EXEC loads the bytes present in the last resident page. Keep the
         * explicit overlay loader limited to the declared module body. */
        resident_end = (size_t)pages * 512u;
        if (resident_end > image->size) resident_end = image->size;
        image->body = (overlay ? declared : resident_end) - image->header;
        if (image->body > 0x90000u) return 8u;
        /* MS-DOS itself never looks at the new-executable offset (XXEMUL_DOS_EXE). */
        if (!overlay && image->header >= 64u && !dos_rules) {
            uint32_t other = (uint32_t)dos_word(p + 60u) | ((uint32_t)dos_word(p + 62u) << 16u);
            if (other <= image->size && image->size - other >= 2u && p[other + 1u] == 'E' &&
                (p[other] == 'P' || (p[other] == 'N' && !xxemul_dos_is_ne_family_executable(p, image->size, other)))) {
                return 11u;
            }
        }
        image->minalloc = dos_word(p + 10u);
        image->maxalloc = dos_word(p + 12u);
        image->ss = dos_word(p + 14u);
        image->sp = dos_word(p + 16u);
        image->ip = dos_word(p + 20u);
        image->cs = dos_word(p + 22u);
        for (i = 0; i < image->relocations; ++i) {
            const uint8_t *entry = p + image->table + i * 4u;
            size_t site = (size_t)dos_word(entry + 2u) * 16u + dos_word(entry);
            if (site >= image->body || image->body - site < 2u) return 11u;
        }
    }
    return 0u;
}

static void dos_image_copy(const dos_child_image *image, uint8_t *destination, uint16_t relocation)
{
    memcpy(destination, image->bytes + image->header, image->body);
    for (size_t i = 0u; i < image->relocations; ++i) {
        const uint8_t *entry = image->bytes + image->table + i * 4u;
        uint8_t *at = destination + (size_t)dos_word(entry + 2u) * 16u + dos_word(entry);
        xxemul_dos_write_word(at, (uint16_t)(dos_word(at) + relocation));
    }
}

/* AL=03h loads at the caller's segment, with no PSP or process transfer. */
static uint16_t dos_load_overlay(xxemul *emulator, const dos_child_image *image)
{
    uint8_t parameters[4];
    uint32_t destination;
    dos_real_read(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX], parameters, sizeof(parameters));
    destination = (uint32_t)dos_word(parameters) << 4u;
    if (destination >= 0xa0000u || image->body > 0xa0000u - destination) return 8u;
    dos_image_copy(image, emulator->region_data + destination, dos_word(parameters + 2u));
    return 0u;
}

/* Reuse the conventional MCB allocator without changing the calling state. */
static uint16_t dos_process_memory(xxemul *emulator, uint16_t function, uint16_t argument, uint16_t *value)
{
    xxemul_x86_state saved = emulator->x86;
    xxemul_status status;
    uint16_t error;
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, (uint16_t)(function << 8u));
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, argument);
    if (function == 0x49u) emulator->x86.segment[XXEMUL_X86_ES] = argument;
    if (function == 0x4au) emulator->x86.segment[XXEMUL_X86_ES] = emulator->psp_segment;
    status = xxemul_msdos_interrupt(emulator, 0x21u);
    error = status != XXEMUL_STATUS_OK ? 8u : emulator->x86.flags & DOS_CF ? (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX] : 0u;
    if (value) *value = (uint16_t)emulator->x86.gpr[error ? XXEMUL_X86_RBX : XXEMUL_X86_RAX];
    emulator->x86 = saved;
    return error;
}

static void dos_process_handles(xxemul *emulator, dos_session *session)
{
    uint8_t *psp = emulator->region_data + ((uint32_t)emulator->psp_segment << 4u);
    unsigned i;
    for (i = 0; i < DOS_MAX_HANDLES; ++i) {
        uint8_t value = dos_handle_open(&session->handles[i]) ? session->handles[i].sft : 0xffu;
        emulator->region_data[dos_jft_address(emulator, (uint16_t)i)] = value;
        if (i < 20u) psp[0x18u + i] = value;
        dos_sft_fill(emulator, session, (uint16_t)i);
    }
}

static void dos_process_segments(xxemul *emulator)
{
    unsigned i;
    for (i = 0; i < 6u; ++i) {
        xxemul_x86_segment_cache *cache = emulator->dos_segments + i;
        cache->base = (uint32_t)emulator->x86.segment[i] << 4u;
        cache->limit = 0xffffu;
        cache->access = i == XXEMUL_X86_CS ? 0x9bu : 0x93u;
        cache->flags = 0u;
        cache->valid = 1u;
    }
}

static int dos_is_shell_name(const char *name)
{
    static const char shell[] = "COMMAND.COM";
    size_t length = strlen(name), i;
    if (length < sizeof(shell) - 1u) return 0;
    name += length - (sizeof(shell) - 1u);
    for (i = 0; i < sizeof(shell) - 1u; ++i)
        if (toupper((unsigned char)name[i]) != shell[i]) return 0;
    return length == sizeof(shell) - 1u || name[-1] == '\\' || name[-1] == '/' || name[-1] == ':';
}

/* Splits a "/C program args" command tail: program goes to name, tail becomes " args". */
static int dos_shell_program(uint8_t tail[128], char name[DOS_MAX_GUEST_PATH])
{
    uint8_t rest[128] = {0};
    size_t end = tail[0] > 126u ? 126u : tail[0], at = 1u, length = 0;
    ++end;
    while (at < end && (tail[at] == ' ' || tail[at] == '\t')) ++at;
    if (at + 2u > end || tail[at] != '/' || toupper(tail[at + 1u]) != 'C') return 0;
    at += 2u;
    while (at < end && (tail[at] == ' ' || tail[at] == '\t')) ++at;
    while (at < end && tail[at] > ' ' && tail[at] != '/') {
        if (tail[at] == '<' || tail[at] == '>' || tail[at] == '|' || length + 5u >= DOS_MAX_GUEST_PATH) return 0;
        name[length++] = (char)tail[at++];
    }
    if (!length) return 0;
    for (size_t i = at; i < end; ++i) if (tail[i] == '<' || tail[i] == '>' || tail[i] == '|') return 0;
    name[length] = 0;
    rest[0] = (uint8_t)(end - at);
    memcpy(rest + 1u, tail + at, end - at);
    rest[1u + end - at] = 0x0du;
    memcpy(tail, rest, sizeof(rest));
    return 1;
}

xxemul_status xxemul_dos_files_exec(xxemul *emulator)
{
    dos_session *session;
    dos_parent parent;
    dos_handle inherited[DOS_MAX_HANDLES] = {{0}};
    dos_child_image image = {0};
    char name[DOS_MAX_GUEST_PATH], host[DOS_MAX_PATH];
    uint8_t block[14], tail[128] = {0}, fcb[32] = {0}, *environment = NULL;
    uint16_t env_segment, env_block = 0, child = 0, allocation = 0, largest = 0, load = 0;
    uint16_t error = 0, command_segment, command_offset;
    size_t env_size = 0, env_capacity = 0x8000u + DOS_MAX_GUEST_PATH + 4u, i;
    uint32_t minimum, maximum, body_paragraphs;
    unsigned drive;
    xxemul_x86_state state;
    uint8_t function;
    int shell = 0, builtin_shell = 0;

    if (!emulator || !emulator->dos_mode) return XXEMUL_STATUS_INVALID_ARGUMENT;
    function = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    dos_lock();
    session = dos_find(emulator);
    dos_unlock();
    if (!session || (function != 0u && function != 3u) || (emulator->dos_cr0 & 1u) || emulator->mode != XXEMUL_MODE_X86_16) {
        dos_result(emulator, 1u, 1);
        return XXEMUL_STATUS_OK;
    }
    if (function == 0u && session->depth >= DOS_MAX_PROCESS_DEPTH) {
        dos_result(emulator, 8u, 1);
        return XXEMUL_STATUS_OK;
    }
    for (i = 0; i < 6u; ++i)
        if (emulator->dos_segments[i].valid && (emulator->dos_segments[i].base != (uint32_t)emulator->x86.segment[i] * 16u || emulator->dos_segments[i].flags)) {
            dos_result(emulator, 1u, 1);
            return XXEMUL_STATUS_OK;
        }
    if (!dos_guest_name(emulator, name, sizeof(name))) {
        dos_result(emulator, 3u, 1);
        return XXEMUL_STATUS_OK;
    }
    error = dos_child_read(session, name, host, &drive, &image, function == 3u, emulator->dos_exe_rules);
    if ((error == 2u || error == 3u) && function == 0u && dos_is_shell_name(name)) {
        /* No command interpreter is on the drive. The program of a plain "COMMAND.COM /C program args"
         * starts directly, with all the memory; everything else goes to the built-in interpreter. */
        dos_real_read(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX], block, sizeof(block));
        dos_real_read(emulator, dos_word(block + 4u), dos_word(block + 2u), tail, sizeof(tail));
        shell = dos_shell_program(tail, name);
        if (shell) {
            static const char *const extensions[] = {".COM", ".EXE"};
            const size_t length = strlen(name);
            const char *leaf = name;
            error = 2u;
            for (i = 0; i < length; ++i) if (name[i] == '\\' || name[i] == '/' || name[i] == ':') leaf = name + i + 1u;
            if (strchr(leaf, '.')) {
                /* a batch file is no program image */
                if (dos_same_name(strrchr(leaf, '.'), extensions[0]) || dos_same_name(strrchr(leaf, '.'), extensions[1]))
                    error = dos_child_read(session, name, host, &drive, &image, 0, emulator->dos_exe_rules);
            }
            else for (i = 0; i < 2u && error == 2u; ++i) {
                strcpy(name + length, extensions[i]);
                error = dos_child_read(session, name, host, &drive, &image, 0, emulator->dos_exe_rules);
            }
        }
        if (!shell || error) {
            free(image.bytes);
            memset(&image, 0, sizeof(image));
            image.bytes = (uint8_t *)malloc(sizeof(dos_command_com));
            error = image.bytes ? 0u : 8u;
            if (image.bytes) memcpy(image.bytes, dos_command_com, sizeof(dos_command_com));
            image.size = image.body = sizeof(dos_command_com);
            drive = DOS_WORKDIR_DRIVE;
            shell = 0;
            builtin_shell = 1;
        }
    }
    if (function == 3u) {
        if (!error) error = dos_load_overlay(emulator, &image);
        free(image.bytes);
        dos_result(emulator, error, error != 0u);
        return XXEMUL_STATUS_OK;
    }
    if (error) goto fail;
    dos_real_read(emulator, emulator->x86.segment[XXEMUL_X86_ES], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX], block, sizeof(block));
    command_offset = dos_word(block + 2u);
    command_segment = dos_word(block + 4u);
    /* DOS EXEC copies the caller's full command buffer into the child PSP.
     * The child can interpret an application-specific tail. */
    if (!shell) dos_real_read(emulator, command_segment, command_offset, tail, sizeof(tail));
    for (i = 0; i < 2u && !shell; ++i) {
        uint16_t offset = dos_word(block + 6u + i * 4u), segment = dos_word(block + 8u + i * 4u);
        if (offset || segment) dos_real_read(emulator, segment, offset, fcb + i * 16u, 16u);
    }
    env_segment = dos_word(block);
    if (!env_segment) env_segment = dos_word(emulator->region_data + ((uint32_t)emulator->psp_segment << 4u) + 0x2cu);
    environment = (uint8_t *)calloc(1u, env_capacity);
    if (!environment) {
        error = 8u;
        goto fail;
    }
    if (env_segment) {
        for (env_size = 0; env_size < 0x8000u; ++env_size) {
            dos_real_read(emulator, env_segment, (uint16_t)env_size, environment + env_size, 1u);
            if (env_size && !environment[env_size] && !environment[env_size - 1u]) {
                ++env_size;
                break;
            }
        }
        if (env_size == 0x8000u && !(environment[env_size - 1u] == 0 && environment[env_size - 2u] == 0)) {
            error = 10u;
            goto fail;
        }
    } else env_size = 2u;
    environment[env_size++] = 1u;
    environment[env_size++] = 0u;
    {
        char native_relative[DOS_MAX_GUEST_PATH];
        const char *relative = builtin_shell ? DOS_SHELL_PATH + 3 : dos_drive_image(session, drive) ? host :
                               xxemul_host_path_relative(session->drives[drive].root, host);
        if (!relative || (!builtin_shell && !dos_drive_image(session, drive) &&
                          !xxemul_host_dos_filename(native_relative, sizeof(native_relative), relative))) {
            error = 10u;
            goto fail;
        }
        if (!builtin_shell && !dos_drive_image(session, drive)) relative = native_relative;
        while (*relative == '/' || *relative == '\\') ++relative;
        if (strlen(relative) > DOS_MAX_GUEST_PATH - 4u) {
            error = 10u;
            goto fail;
        }
        environment[env_size++] = (uint8_t)('A' + drive);
        environment[env_size++] = ':';
        environment[env_size++] = '\\';
        while (*relative) {
            uint8_t c = (uint8_t)*relative++;
            environment[env_size++] = c == '/' ? '\\' : (uint8_t)toupper(c);
        }
        environment[env_size++] = 0u;
    }
    memset(&parent, 0, sizeof(parent));
    parent.state = emulator->x86;
    memcpy(parent.segments, emulator->dos_segments, sizeof(parent.segments));
    parent.mode = emulator->mode;
    parent.psp = emulator->psp_segment;
    parent.dta_segment = emulator->dos_dta_segment;
    parent.dta_selector = emulator->dos_dta_selector;
    parent.dta_offset = emulator->dos_dta_offset;
    memcpy(parent.vectors, emulator->region_data + 0x22u * 4u, sizeof(parent.vectors));
    parent.state.ip = emulator->dos_call_next_ip;
    if (emulator->x86.segment[XXEMUL_X86_CS] == 0xf000u && emulator->x86.ip == 0x100u) {
        uint8_t frame[6];
        uint16_t sp = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSP];
        dos_real_read(emulator, emulator->x86.segment[XXEMUL_X86_SS], sp, frame, sizeof(frame));
        parent.state.ip = dos_word(frame);
        parent.state.segment[XXEMUL_X86_CS] = dos_word(frame + 2u);
        parent.state.flags = dos_word(frame + 4u) | 2u;
        parent.state.gpr[XXEMUL_X86_RSP] = (parent.state.gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (uint16_t)(sp + 6u);
        parent.segments[XXEMUL_X86_CS].base = (uint32_t)parent.state.segment[XXEMUL_X86_CS] << 4u;
        parent.segments[XXEMUL_X86_CS].limit = 0xffffu;
        parent.segments[XXEMUL_X86_CS].flags = 0;
        parent.segments[XXEMUL_X86_CS].access = 0x9bu;
        parent.segments[XXEMUL_X86_CS].valid = 1;
    }
    parent.state.flags &= ~DOS_CF;
    parent.state.gpr[XXEMUL_X86_RAX] = 0;
    for (i = 0u; i < DOS_MAX_HANDLES; ++i)
        if (dos_handle_open(&session->handles[i]) && !session->handles[i].no_inherit) {
            inherited[i] = session->handles[i];
            inherited[i].host_path = NULL;
            if (session->handles[i].host_path) {
                inherited[i].host_path = (char *)malloc(strlen(session->handles[i].host_path) + 1u);
                if (!inherited[i].host_path) {
                    error = 8u;
                    goto fail;
                }
                strcpy(inherited[i].host_path, session->handles[i].host_path);
            }
        }
    error = dos_process_memory(emulator, 0x48u, (uint16_t)((env_size + 15u) / 16u + DOS_MAX_HANDLES / 16u), &env_block);
    if (error) goto fail;
    dos_process_memory(emulator, 0x48u, 0xffffu, &largest);
    body_paragraphs = (uint32_t)((image.body + 15u) / 16u);
    minimum = image.mz ? 16u + body_paragraphs + image.minalloc : (uint32_t)((image.body + 0x100u + 15u) / 16u);
    maximum = !image.mz || !image.maxalloc ? largest : 16u + body_paragraphs + image.maxalloc;
    if (minimum > largest || minimum > 0xffffu) {
        error = 8u;
        goto fail;
    }
    if (maximum > largest) maximum = largest;
    if (maximum < minimum) maximum = minimum;
    allocation = (uint16_t)maximum;
    error = dos_process_memory(emulator, 0x48u, allocation, &child);
    if (error) goto fail;
    load = image.mz && !image.minalloc && !image.maxalloc ? (uint16_t)(child + allocation - body_paragraphs) : (uint16_t)(child + 16u);
    state = emulator->x86;
    memset(state.gpr, 0, sizeof(state.gpr));
    for (i = 0; i < 6u; ++i) state.segment[i] = child;
    state.ip = image.mz ? image.ip : 0x100u;
    state.segment[XXEMUL_X86_CS] = image.mz ? (uint16_t)(load + image.cs) : child;
    state.segment[XXEMUL_X86_SS] = image.mz ? (uint16_t)(load + image.ss) : child;
    state.gpr[XXEMUL_X86_RSP] = image.mz ? image.sp : (uint16_t)((allocation >= 0x1000u ? 0x10000u : (uint32_t)allocation * 16u) - 2u);
    state.gpr[XXEMUL_X86_RAX] = (fcb[0] <= 26u ? 0u : 0xffu) | (fcb[16] <= 26u ? 0u : 0xff00u);
    state.flags = 0x202u;
    {
        uint32_t begin = (uint32_t)child * 16u, end = begin + (uint32_t)allocation * 16u;
        uint32_t pc = (uint32_t)state.segment[XXEMUL_X86_CS] * 16u + (uint16_t)state.ip;
        uint32_t stack_base = (uint32_t)state.segment[XXEMUL_X86_SS] * 16u;
        uint32_t stack = (uint32_t)state.segment[XXEMUL_X86_SS] * 16u + (uint16_t)(state.gpr[XXEMUL_X86_RSP] - 2u);
        if (end > 0xa0000u || (uint32_t)load * 16u + image.body > end || pc < begin + 0x100u || pc >= end || stack_base >= 0xa0000u ||
            stack_base + (uint16_t)state.gpr[XXEMUL_X86_RSP] > 0xa0000u || stack < begin + 0x100u || stack > end - 2u) {
            error = 11u;
            goto fail;
        }
    }
    /* All fallible work is complete. Commit only to child-owned memory. */
    {
        uint8_t *psp = emulator->region_data + ((uint32_t)child << 4u);
        uint8_t *body = emulator->region_data + ((uint32_t)load << 4u);
        memset(psp, 0, 256u);
        psp[0] = 0xcd;
        psp[1] = 0x20;
        xxemul_dos_write_word(psp + 2u, (uint16_t)(child + allocation));
        xxemul_dos_write_word(psp + 0x16u, parent.psp);
        xxemul_dos_write_word(psp + 0x2cu, env_block);
        xxemul_dos_write_word(psp + 0x32u, DOS_MAX_HANDLES);
        xxemul_dos_write_word(psp + 0x34u, 0u);
        xxemul_dos_write_word(psp + 0x36u, (uint16_t)(env_block + (env_size + 15u) / 16u));
        memcpy(psp + 0x0au, parent.vectors, 12u);
        xxemul_dos_write_word(psp + 0x0au, (uint16_t)parent.state.ip);
        xxemul_dos_write_word(psp + 0x0cu, parent.state.segment[XXEMUL_X86_CS]);
        memcpy(emulator->region_data + 0x22u * 4u, psp + 0x0au, 4u);
        psp[0x50] = 0xcd;
        psp[0x51] = 0x21;
        psp[0x52] = 0xcb;
        memcpy(psp + 0x80u, tail, sizeof(tail));
        memcpy(psp + 0x5cu, fcb, sizeof(fcb));
        memcpy(emulator->region_data + ((uint32_t)env_block << 4u), environment, env_size);
        dos_image_copy(&image, body, load);
        if (!image.mz) xxemul_dos_write_word(psp + (uint16_t)state.gpr[XXEMUL_X86_RSP], 0u);
        xxemul_dos_write_word(emulator->region_data + (((uint32_t)child - 1u) << 4u) + 1u, child);
        xxemul_dos_write_word(emulator->region_data + (((uint32_t)env_block - 1u) << 4u) + 1u, child);
    }
    memcpy(parent.handles, session->handles, sizeof(parent.handles));
    parent.searches = session->searches;
    parent.input_buffer = session->input_buffer;
    parent.input_count = session->input_count;
    parent.input_pending = session->input_pending;
    parent.flush_pending = session->flush_pending;
    parent.flush_function = session->flush_function;
    parent.flush_cs = session->flush_cs;
    parent.flush_ip = session->flush_ip;
    parent.flush_ds = session->flush_ds;
    parent.flush_dx = session->flush_dx;
    parent.cr0 = emulator->dos_cr0;
    parent.gdtr_base = emulator->dos_gdtr_base;
    parent.gdtr_limit = emulator->dos_gdtr_limit;
    parent.idtr_base = emulator->dos_idtr_base;
    parent.idtr_limit = emulator->dos_idtr_limit;
    parent.ldtr_selector = emulator->dos_ldtr_selector;
    parent.ldtr_base = emulator->dos_ldtr_base;
    parent.ldtr_limit = emulator->dos_ldtr_limit;
    parent.tr_selector = emulator->dos_tr_selector;
    parent.tr_base = emulator->dos_tr_base;
    parent.tr_limit = emulator->dos_tr_limit;
    parent.dpmi_prepared = emulator->dos_dpmi_prepared;
    if (emulator->dos_dpmi_next_selector == 0u) emulator->dos_dpmi_prepared = 0u; /* the child probes its own memory block */
    session->parents[session->depth++] = parent;
    memcpy(session->handles, inherited, sizeof(session->handles));
    session->searches = NULL;
    session->input_pending = 0;
    session->flush_pending = 0;
    session->child_status = 0;
    session->parents[session->depth - 1u].process_psp = session->process_psp;
    session->process_psp = child;
    emulator->psp_segment = child;
    emulator->dos_dta_segment = child;
    emulator->dos_dta_selector = 0u;
    emulator->dos_dta_offset = 0x80u;
    emulator->x86 = state;
    emulator->mode = XXEMUL_MODE_X86_16;
    emulator->halted = 0;
    dos_process_segments(emulator);
    dos_process_handles(emulator, session);
    emulator->dos_context_transfer = 1u;
    free(image.bytes);
    free(environment);
    return XXEMUL_STATUS_OK;
fail:
    if (child) dos_process_memory(emulator, 0x49u, child, NULL);
    if (env_block) dos_process_memory(emulator, 0x49u, env_block, NULL);
    for (i = 0u; i < DOS_MAX_HANDLES; ++i) free(inherited[i].host_path);
    free(image.bytes);
    free(environment);
    dos_result(emulator, error ? error : 11u, 1);
    return XXEMUL_STATUS_OK;
}

static int dos_return_to_parent(xxemul *emulator, uint8_t code, uint16_t resident_paragraphs, xxemul_status *status)
{
    dos_session *session;
    dos_parent *parent;
    uint8_t vectors[12];
    uint16_t segment = xxemul_dos_files_mcb_head(emulator);
    unsigned i;
    dos_lock();
    session = dos_find(emulator);
    dos_unlock();
    if (!session || !session->depth) return 0;
    /* A child that is the DPMI client may end in protected mode: the host state is dropped below. */
    if (((emulator->dos_cr0 & 1u) || emulator->mode != XXEMUL_MODE_X86_16) &&
        !(emulator->dos_dpmi_next_selector != 0u && emulator->dos_dpmi_owner_depth == session->depth)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    dos_real_read(emulator, emulator->psp_segment, 0x0au, vectors, sizeof(vectors));
    /* Validate the complete chain before resizing or freeing any child-owned block. */
    for (;;) {
        uint8_t *mcb = emulator->region_data + ((uint32_t)segment << 4u);
        uint32_t next = (uint32_t)segment + 1u + dos_word(mcb + 3u);
        if ((mcb[0] != 'M' && mcb[0] != 'Z') || next > 0xa000u || next <= segment) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (mcb[0] == 'Z') break;
        segment = (uint16_t)next;
    }
    if (resident_paragraphs) {
        /* Inherited open descriptions remain in the parent. Resident private
         * file tables would need their own PSP-based DOS handle routing. */
        for (i = 0u; i < DOS_MAX_HANDLES; ++i) {
            if (session->handles[i].device && session->handles[i].owner == emulator->psp_segment) {
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            }
        }
        for (i = 0u; i < DOS_MAX_FCB_FILES; ++i) {
            if (session->fcb_files[i].device && session->fcb_files[i].process_depth == session->depth) {
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            }
        }
        uint16_t resize_error = dos_process_memory(emulator, 0x4au, resident_paragraphs, NULL);
        /* Insufficient memory leaves the existing block resident. */
        if (resize_error && resize_error != 8u) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    } else {
        segment = xxemul_dos_files_mcb_head(emulator);
        for (;;) {
            uint8_t *mcb = emulator->region_data + ((uint32_t)segment << 4u);
            uint16_t next = (uint16_t)(segment + 1u + dos_word(mcb + 3u));
            if (dos_word(mcb + 1u) == emulator->psp_segment) xxemul_dos_write_word(mcb + 1u, 0u);
            if (mcb[0] == 'Z') break;
            segment = next;
        }
    }
    for (i = 0u; i < DOS_MAX_HANDLES; ++i) dos_drop_handle(session, i);
    dos_close_fcb_files(session, session->depth);
    while (session->searches) {
        dos_search *search = session->searches;
        session->searches = search->next;
        free(search->records);
        free(search);
    }
    parent = &session->parents[--session->depth];
    memcpy(session->handles, parent->handles, sizeof(session->handles));
    session->searches = parent->searches;
    session->input_buffer = parent->input_buffer;
    session->input_count = parent->input_count;
    session->input_pending = parent->input_pending;
    session->flush_pending = parent->flush_pending;
    session->flush_function = parent->flush_function;
    session->flush_cs = parent->flush_cs;
    session->flush_ip = parent->flush_ip;
    session->flush_ds = parent->flush_ds;
    session->flush_dx = parent->flush_dx;
    session->child_status = (uint16_t)((resident_paragraphs ? 0x0300u : 0u) | code);
    if (emulator->dos_dpmi_next_selector != 0u && emulator->dos_dpmi_owner_depth == session->depth + 1u && resident_paragraphs && !session->suspended[session->depth]) {
        /* A client that stays resident (Borland's RTM.EXE) keeps its DPMI session: its protected-mode
         * code serves the parent, which enters it through the raw mode switch. The tables stay live,
         * and only the CPU mode comes back from the parent. */
        emulator->dos_dpmi_owner_depth = (uint8_t)session->depth;
        emulator->dos_cr0 = parent->cr0;
    } else if (emulator->dos_dpmi_next_selector != 0u && emulator->dos_dpmi_owner_depth == session->depth + 1u) {
        xxemul_dpmi_release(emulator);
        emulator->dos_cr0 = parent->cr0;
        emulator->dos_gdtr_base = parent->gdtr_base;
        emulator->dos_gdtr_limit = parent->gdtr_limit;
        emulator->dos_idtr_base = parent->idtr_base;
        emulator->dos_idtr_limit = parent->idtr_limit;
        emulator->dos_ldtr_selector = parent->ldtr_selector;
        emulator->dos_ldtr_base = parent->ldtr_base;
        emulator->dos_ldtr_limit = parent->ldtr_limit;
        emulator->dos_tr_selector = parent->tr_selector;
        emulator->dos_tr_base = parent->tr_base;
        emulator->dos_tr_limit = parent->tr_limit;
    }
    if (session->suspended[session->depth]) {
        dos_suspended_client *saved = session->suspended[session->depth];
        memcpy((uint8_t *)emulator + offsetof(xxemul, dos_dpmi_next_selector), saved->allocation, sizeof(saved->allocation));
        memcpy((uint8_t *)emulator + offsetof(xxemul, dos_dpmi_callbacks), saved->dispatch, sizeof(saved->dispatch));
        memcpy(emulator->region_data + DPMI_STACK_START, saved->stacks, sizeof(saved->stacks));
        memcpy(emulator->region_data + DPMI_TABLE_START, saved->region, saved->bytes);
        emulator->dos_dpmi_prepared = saved->prepared;
        emulator->dos_dpmi_client32 = saved->client32;
        free(saved);
        session->suspended[session->depth] = NULL;
    }
    if (emulator->dos_dpmi_next_selector == 0u) emulator->dos_dpmi_prepared = parent->dpmi_prepared;
    emulator->x86 = parent->state;
    emulator->mode = parent->mode;
    memcpy(emulator->dos_segments, parent->segments, sizeof(parent->segments));
    /* DOS restores the parent context, then transfers to the child's saved INT 22h address. */
    emulator->x86.ip = dos_word(vectors);
    emulator->x86.segment[XXEMUL_X86_CS] = dos_word(vectors + 2u);
    emulator->dos_segments[XXEMUL_X86_CS].base = (uint32_t)emulator->x86.segment[XXEMUL_X86_CS] << 4u;
    emulator->psp_segment = parent->psp;
    session->process_psp = parent->process_psp;
    emulator->dos_dta_segment = parent->dta_segment;
    emulator->dos_dta_selector = parent->dta_selector;
    emulator->dos_dta_offset = parent->dta_offset;
    memcpy(emulator->region_data + 0x22u * 4u, vectors, sizeof(vectors));
    emulator->halted = 0;
    emulator->dos_context_transfer = 1u;
    dos_process_handles(emulator, session);
    *status = XXEMUL_STATUS_OK;
    return 1;
}

int xxemul_dos_files_return_to_parent(xxemul *emulator, uint8_t code, xxemul_status *status)
{
    return dos_return_to_parent(emulator, code, 0u, status);
}

int xxemul_dos_files_return_resident(xxemul *emulator, uint8_t code, uint16_t paragraphs, xxemul_status *status)
{
    /* Keep the modeled PSP as well as the bytes requested by the program. */
    return dos_return_to_parent(emulator, code, paragraphs < 16u ? 16u : paragraphs, status);
}

void xxemul_dos_files_note_call(xxemul *emulator)
{
    dos_session *session;
    unsigned index, slot;
    if (!(emulator->dos_int21_frame & 0x10000u)) return;
    dos_lock();
    session = dos_find(emulator);
    if (session) {
        slot = session->call_next;
        for (index = 0u; index < 16u; ++index)
            if (session->calls[index].psp == emulator->psp_segment) {
                slot = index;
                break;
            }
        if (slot == session->call_next) session->call_next = (uint8_t)((session->call_next + 1u) % 16u);
        session->calls[slot].psp = emulator->psp_segment;
        session->calls[slot].ax = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];
        session->calls[slot].bx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
        session->calls[slot].cx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
        session->calls[slot].dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
        session->calls[slot].si = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI];
        session->calls[slot].di = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDI];
        session->calls[slot].bp = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBP];
        session->calls[slot].ds = emulator->x86.segment[XXEMUL_X86_DS];
        session->calls[slot].es = emulator->x86.segment[XXEMUL_X86_ES];
        session->calls[slot].ss = emulator->x86.segment[XXEMUL_X86_SS];
        session->calls[slot].frame = (uint16_t)emulator->dos_int21_frame;
    }
    dos_unlock();
}

/* AH=26h (DX = new PSP, a copy of the current one) and AH=55h (DOS 3+: a child PSP that becomes
 * current, SI = its memory top). The new PSP shares the process's file table. */
static uint16_t dos_create_psp(xxemul *emulator, int child)
{
    uint16_t segment = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint32_t to = (uint32_t)segment << 4u, from = (uint32_t)emulator->psp_segment << 4u;
    uint8_t *psp;
    if (to + 0x100u > emulator->region_size || from + 0x100u > emulator->region_size) return 8u;
    if (to != from) memmove(emulator->region_data + to, emulator->region_data + from, 0x100u);
    psp = emulator->region_data + to;
    memcpy(psp + 0x0au, emulator->region_data + 0x22u * 4u, 12u);
    if (child) {
        xxemul_dos_write_word(psp + 0x02u, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI]);
        xxemul_dos_write_word(psp + 0x16u, emulator->psp_segment);
        emulator->psp_segment = segment;
        emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | 0xf0u;
    }
    emulator->x86.flags &= ~DOS_CF;
    return 0u;
}

/* AH=00h/4Ch (or INT 20h) for a PSP that was not started by EXEC (made with 26h/55h): DOS ends just that
 * PSP: vectors 22h-24h back from it, its open files closed, its memory freed, the parent PSP current with
 * its DTA at PSP:80h, and the parent's registers of its last INT 21h resumed at the terminate address. */
int xxemul_dos_files_end_psp(xxemul *emulator, uint8_t code, xxemul_status *status)
{
    dos_session *session;
    uint16_t current = emulator->psp_segment, parent, segment, handle;
    uint8_t *psp;
    unsigned index;
    int found = -1;

    if ((emulator->dos_cr0 & 1u) || emulator->mode != XXEMUL_MODE_X86_16) return 0;
    dos_lock();
    session = dos_find(emulator);
    if (!session || current == session->process_psp || ((uint32_t)current << 4u) + 0x100u > emulator->region_size) {
        dos_unlock();
        return 0;
    }
    psp = emulator->region_data + ((uint32_t)current << 4u);
    parent = dos_word(psp + 0x16u);
    if (parent == current || parent == 0u) {
        dos_unlock();
        return 0;
    }
    memcpy(emulator->region_data + 0x22u * 4u, psp + 0x0au, 12u);
    for (handle = 0u; handle < DOS_MAX_HANDLES; ++handle)
        if (session->handles[handle].device && session->handles[handle].owner == current) {
            dos_drop_handle(session, handle);
            dos_set_jft_entry(emulator, handle, 0xffu);
            dos_sft_update(emulator, session, handle);
        }
    segment = xxemul_dos_files_mcb_head(emulator);
    for (;;) {
        uint8_t *mcb = emulator->region_data + ((uint32_t)segment << 4u);
        if (((uint32_t)segment << 4u) + 16u > emulator->region_size || (mcb[0] != 'M' && mcb[0] != 'Z')) break;
        if (dos_word(mcb + 1u) == current) xxemul_dos_write_word(mcb + 1u, 0u);
        if (mcb[0] == 'Z') break;
        segment = (uint16_t)(segment + 1u + dos_word(mcb + 3u));
    }
    session->child_status = code;
    for (index = 0u; index < 16u; ++index)
        if (session->calls[index].psp == parent) found = (int)index;
    emulator->psp_segment = parent;
    emulator->dos_dta_segment = parent;
    emulator->dos_dta_offset = 0x80u;
    emulator->dos_dta_selector = 0u;
    if (found >= 0) {
        uint16_t frame = session->calls[found].frame;
        uint32_t flags_at = ((uint32_t)session->calls[found].ss << 4u) + (uint16_t)(frame + 4u);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, session->calls[found].ax);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBX, session->calls[found].bx);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, session->calls[found].cx);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, session->calls[found].dx);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RSI, session->calls[found].si);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDI, session->calls[found].di);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RBP, session->calls[found].bp);
        emulator->x86.segment[XXEMUL_X86_DS] = session->calls[found].ds;
        emulator->x86.segment[XXEMUL_X86_ES] = session->calls[found].es;
        emulator->x86.segment[XXEMUL_X86_SS] = session->calls[found].ss;
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RSP, (uint16_t)(frame + 6u));
        if (flags_at + 2u <= emulator->region_size)
            emulator->x86.flags = (dos_word(emulator->region_data + flags_at) & 0x0fd5u) | 2u;
    }
    emulator->x86.segment[XXEMUL_X86_CS] = dos_word(psp + 0x0cu);
    emulator->x86.ip = dos_word(psp + 0x0au);
    dos_process_segments(emulator);
    emulator->dos_context_transfer = 1u;
    dos_unlock();
    *status = XXEMUL_STATUS_OK;
    return 1;
}

uint16_t xxemul_dos_files_child_status(xxemul *emulator)
{
    dos_session *session;
    uint16_t result = 0;
    dos_lock();
    session = dos_find(emulator);
    if (session) {
        result = session->child_status;
        session->child_status = 0;
    }
    dos_unlock();
    return result;
}

/* Only pay for a snapshot if the child actually probes for DPMI.
 * At this point the parent is not executing and its transition stack
 * must survive even if the child uses the same descriptor numbers. */
int xxemul_dos_suspend_dpmi(xxemul *emulator)
{
    const uint32_t end = emulator->dos_dpmi_heap_next;
    dos_suspended_client *saved = NULL;
    dos_session *session;
    if (end < XXEMUL_DPMI_HEAP_BASE || end > emulator->region_size) return 0;
    dos_lock();
    session = dos_find(emulator);
    if (session && session->depth && !session->suspended[session->depth - 1u]) {
        const uint32_t bytes = end - DPMI_TABLE_START;
        saved = (dos_suspended_client *)calloc(1, sizeof(*saved) + bytes);
        if (saved) {
            saved->bytes = bytes;
            saved->prepared = emulator->dos_dpmi_prepared;
            saved->client32 = emulator->dos_dpmi_client32;
            memcpy(saved->allocation, (uint8_t *)emulator + offsetof(xxemul, dos_dpmi_next_selector), sizeof(saved->allocation));
            memcpy(saved->dispatch, (uint8_t *)emulator + offsetof(xxemul, dos_dpmi_callbacks), sizeof(saved->dispatch));
            memcpy(saved->stacks, emulator->region_data + DPMI_STACK_START, sizeof(saved->stacks));
            memcpy(saved->region, emulator->region_data + DPMI_TABLE_START, bytes);
            session->suspended[session->depth - 1u] = saved;
            xxemul_dpmi_release(emulator);
        }
    }
    dos_unlock();
    return saved != NULL;
}

unsigned xxemul_dos_files_depth(xxemul *emulator)
{
    dos_session *session;
    unsigned depth;
    dos_lock();
    session = dos_find(emulator);
    depth = session ? session->depth : 0u;
    dos_unlock();
    return depth;
}

int xxemul_dos_files_child_active(xxemul *emulator)
{
    dos_session *session;
    int active;
    dos_lock();
    session = dos_find(emulator);
    active = session && session->depth;
    dos_unlock();
    return active;
}

static uint16_t dos_make_directory(xxemul *emulator, const dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH], host[DOS_MAX_PATH];
    uint16_t error;

    if (!dos_guest_name(emulator, guest, sizeof(guest))) return 3u;
    unsigned mdrive;
    char mrel[DOS_MAX_GUEST_PATH];
    error = dos_drive_path(session, guest, &mdrive, mrel, sizeof(mrel));
    if (error) return error;
    xxemul_fat *mimage = dos_drive_image(session, mdrive);
    if (mimage) {
        uint16_t ferr = xxemul_fat_mkdir(mimage, mrel);
        if (ferr) return dos_fat_error(ferr);
        dos_result(emulator, 0u, 0);
        return 0u;
    }
    if (xxemul_host_resolve_dos(session->drives[mdrive].root, mrel, host, sizeof(host), 1)) return 3u;
    if (xxemul_host_directory_create(host) != 0) return errno == ENOENT ? 3u : 5u;
    dos_result(emulator, 0u, 0);
    return 0u;
}

static uint16_t dos_remove_directory(xxemul *emulator, const dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH], relative[DOS_MAX_GUEST_PATH], host[DOS_MAX_PATH];
    unsigned drive;
    uint16_t error;
    xxemul_fat *image;

    if (!session || !dos_guest_name(emulator, guest, sizeof(guest)) || !guest[0]) return 3u;
    error = dos_drive_path(session, guest, &drive, relative, sizeof(relative));
    if (error) return error;
    if (!relative[0]) return 5u;
    if (dos_same_name(session->drives[drive].directory, relative)) return 16u; /* the current directory */
    image = dos_drive_image(session, drive);
    if (image) {
        error = xxemul_fat_rmdir(image, relative);
        if (error) return dos_fat_error(error);
    } else {
        if (xxemul_host_resolve_dos(session->drives[drive].root, relative, host, sizeof(host), 2)) return 3u;
        if (xxemul_host_directory_remove(host) != 0) return errno == ENOENT ? 3u : 5u;
    }
    dos_result(emulator, 0u, 0);
    return 0u;
}

static uint16_t dos_change_directory(xxemul *emulator, dos_session *session)
{
    char guest[DOS_MAX_GUEST_PATH], host[DOS_MAX_PATH], relative[DOS_CURRENT_DIRECTORY_SIZE];
    unsigned drive;
    if (!session || !dos_guest_name(emulator, guest, sizeof(guest)) || !guest[0]) return 3u;
    uint16_t error = dos_drive_path(session, guest, &drive, relative, sizeof(relative));
    if (error) return error;
    xxemul_fat *cimage = dos_drive_image(session, drive);
    if (cimage) {
        /* The target must exist and be a directory on the image. */
        if (relative[0]) {
            xxemul_fat_entry centry;
            uint16_t ferr = xxemul_fat_stat(cimage, relative, &centry);
            if (ferr) return dos_fat_error(ferr);
            if (!(centry.attributes & XXEMUL_FAT_ATTR_DIRECTORY)) return 3u;
        }
    } else if (xxemul_host_resolve_dos(session->drives[drive].root, relative, host, sizeof(host), 2)) {
        return 3u;
    }
    memcpy(session->drives[drive].directory, relative, strlen(relative) + 1u);
    emulator->x86.flags &= ~DOS_CF;
    return 0u;
}

static uint16_t dos_get_current_directory(xxemul *emulator, const dos_session *session)
{
    unsigned drive = dos_service_drive(session, (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
    if (!dos_drive_mounted(session, drive)) return 15u;
    const char *directory = session ? session->drives[drive].directory : "";
    dos_guest_write(emulator, emulator->x86.segment[XXEMUL_X86_DS], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSI],
                   (const uint8_t *)directory, strlen(directory) + 1u);
    emulator->x86.flags &= ~DOS_CF;
    return 0u;
}

xxemul_status xxemul_dos_files_interrupt(xxemul *emulator, uint8_t function)
{
    dos_session *session;
    uint16_t error = 1u;

    if (emulator == NULL || !emulator->dos_mode) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    dos_lock();
    session = dos_find(emulator);
    switch (function) {
        case 0x0eu: {
            unsigned drive = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX];
            if (session && dos_drive_mounted(session, drive)) session->current_drive = (uint8_t)drive;
            unsigned count = DOS_DRIVE_COUNT;
            while (!dos_drive_mounted(session, count - 1u)) --count;
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | count;
            emulator->x86.flags &= ~DOS_CF;
            error = 0u;
            break;
        }
        case 0x19u: {
            unsigned drive = dos_service_drive(session, 0u);
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | drive;
            emulator->x86.flags &= ~DOS_CF;
            error = 0u;
            break;
        }
        case 0x39u: error = dos_make_directory(emulator, session); break;
        case 0x3au: error = dos_remove_directory(emulator, session); break;
        case 0x3bu: error = dos_change_directory(emulator, session); break;
        case 0x47u: error = dos_get_current_directory(emulator, session); break;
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
        case 0x28u: {
            uint8_t result = dos_fcb_interrupt(emulator, session, function);
            emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | result;
            error = 0u;
            break;
        }
        case 0x44u: {
            uint8_t subfunction = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            uint16_t handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            if (subfunction == 0x0du) {
                error = xxemul_dos_floppy_ioctl(emulator, dos_service_drive(session, (uint8_t)handle), (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX]);
                if (!error) emulator->x86.flags &= ~DOS_CF;
            } else if (subfunction == 8u || subfunction == 9u) {
                unsigned drive = dos_service_drive(session, (uint8_t)handle);
                if (!dos_drive_mounted(session, drive)) {
                    error = 15u;
                } else {
                    if (subfunction == 8u) dos_result(emulator, 1u, 0);
                    else xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 0u);
                    emulator->x86.flags &= ~DOS_CF;
                    error = 0u;
                }
            } else if (subfunction > 1u && subfunction != 6u && subfunction != 7u) {
                error = 1u;
            } else if (session == NULL ? handle > 2u : handle >= DOS_MAX_HANDLES || !dos_handle_open(&session->handles[handle])) {
                error = 6u;
            } else if (session == NULL) {
                if (subfunction == 0u) xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, 0x80d3u);
                else if (subfunction >= 6u) emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | 0xffu;
                emulator->x86.flags &= ~DOS_CF;
                error = 0u;
            } else {
                dos_handle *file = &session->handles[handle];
                int is_device = file->standard || !file->host_path;
                error = 0u;
                if (subfunction == 0u) {
                    /* Device: its information word; file: drive number, clean bit 6 off when written. */
                    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, is_device ? file->device_info : file->drive);
                } else if (subfunction == 1u) {
                    /* Only a device takes new bits (raw/cooked), and DH must be zero. */
                    if (!is_device) error = 1u;
                    else if ((uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX] >> 8u) error = 1u;
                    else file->device_info = (uint16_t)((file->device_info & 0xff00u) | (uint8_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
                } else {
                    uint8_t ready = 0xffu;
                    if (subfunction == 6u) {
                        if (file->standard == 4u || file->standard == 5u) ready = 0u;
                        else if (file->standard) ready = emulator->key_count || emulator->dos_pending_scan ? 0xffu : 0u;
                        else if (file->host_path) {
                            int64_t position = xx_io_tell(file->device), size = xx_io_size(file->device);
                            ready = position >= 0 && size >= 0 && position < size ? 0xffu : 0u;
                        }
                    }
                    emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | ready;
                }
                if (!error) emulator->x86.flags &= ~DOS_CF;
            }
            break;
        }
        case 0x57u: {
            uint8_t subfunction = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
            uint16_t handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            dos_file_metadata metadata;

            xxemul_fat_file *fat_file = dos_handle_fat_file(session, handle);
            if (session == NULL || handle < 5u || handle >= DOS_MAX_HANDLES || session->handles[handle].device == NULL) {
                error = 6u;
            } else if (fat_file) {
                if (subfunction == 0u) {
                    uint16_t fdate = 0u, ftime = 0u;
                    uint16_t ferr = xxemul_fat_file_get_time(fat_file, &fdate, &ftime);
                    if (ferr) error = dos_fat_error(ferr);
                    else {
                        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, ftime);
                        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, fdate);
                        emulator->x86.flags &= ~DOS_CF;
                        error = 0u;
                    }
                } else if (subfunction == 1u) {
                    uint16_t ferr = xxemul_fat_file_set_time(fat_file, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX],
                                                             (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX]);
                    if (ferr) error = dos_fat_error(ferr);
                    else { emulator->x86.flags &= ~DOS_CF; error = 0u; }
                } else {
                    error = 1u;
                }
            } else if (!session->handles[handle].host_path) {
                error = 1u;
            } else if (subfunction == 0u && dos_metadata(session, session->handles[handle].host_path, &metadata)) {
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, metadata.time);
                xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, metadata.date);
                emulator->x86.flags &= ~DOS_CF;
                error = 0u;
            } else if (subfunction == 1u &&
                       dos_set_host_time(session->handles[handle].host_path, (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX])) {
                dos_sft_update(emulator, session, handle);
                emulator->x86.flags &= ~DOS_CF;
                error = 0u;
            } else {
                error = subfunction > 1u ? 1u : 5u;
            }
            break;
        }
        case 0x3cu:
        case 0x3du: error = dos_open_file(emulator, session, function == 0x3cu); break;
        case 0x45u: error = dos_duplicate_file(emulator, session); break;
        case 0x46u: error = dos_force_duplicate(emulator, session); break;
        case 0x26u: error = dos_create_psp(emulator, 0); break;
        case 0x55u: error = dos_create_psp(emulator, 1); break;
        case 0x6cu: error = dos_open_extended(emulator, session); break;
        case 0x5au: error = dos_create_temporary(emulator, session); break;
        case 0x5bu: error = dos_create_new(emulator, session); break;
        case 0x3eu: {
            uint16_t handle = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            if (session == NULL && handle <= 4u) {
                dos_result(emulator, 0u, 0);
                error = 0u;
            } else if (session != NULL && handle < DOS_MAX_HANDLES && session->handles[handle].standard) {
                session->handles[handle].standard = 0u;
                session->handles[handle].no_inherit = 0u;
                dos_set_jft_entry(emulator, handle, 0xffu);
                dos_result(emulator, 0u, 0);
                error = 0u;
            } else if (session != NULL && handle < DOS_MAX_HANDLES && session->handles[handle].device != NULL) {
                int closed = dos_drop_handle(session, handle);
                dos_set_jft_entry(emulator, handle, 0xffu);
                dos_sft_update(emulator, session, handle);
                error = closed == 0 ? 0u : 5u;
                if (error == 0u) {
                    dos_result(emulator, 0u, 0);
                }
            } else {
                error = 6u;
            }
            break;
        }
        case 0x41u: error = dos_delete_file(emulator, session); break;
        case 0x3fu:
        case 0x40u: error = dos_transfer(emulator, session, function == 0x40u); break;
        case 0x42u: error = dos_seek(emulator, session); break;
        case 0x43u: error = dos_file_attributes(emulator, session); break;
        case 0x4eu: error = dos_find_first(emulator, session); break;
        case 0x4fu: error = dos_find_next(emulator, session); break;
        case 0x56u: error = dos_rename_file(emulator, session); break;
        case 0x67u: {
            uint16_t count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
            uint16_t handle;
            uint8_t *psp = emulator->region_data + ((uint32_t)emulator->psp_segment << 4u);
            if (count > DOS_MAX_HANDLES) {
                error = 8u;
                break;
            }
            if (count < 20u) count = 20u;
            /* The backing JFT already has DOS_MAX_HANDLES entries. Shrinking it
             * cannot discard a live handle. */
            for (handle = count; session && handle < DOS_MAX_HANDLES; ++handle) {
                if (session->handles[handle].device) break;
            }
            if (session && handle < DOS_MAX_HANDLES) {
                error = 4u;
                break;
            }
            xxemul_dos_write_word(psp + 0x32u, count);
            dos_result(emulator, 0u, 0);
            error = 0u;
            break;
        }
        default: dos_unlock(); return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (error != 0u) {
        dos_result(emulator, error, 1);
    }
    dos_unlock();
    return XXEMUL_STATUS_OK;
}

/* Save-state of the DOS process session. */
#include "xxemul_dos_files_state.inc"
