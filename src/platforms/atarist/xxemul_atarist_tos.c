/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* A TOS without a ROM. The vectors point at small stubs in low memory, which
 * enter the host through line F opcodes and leave with RTE; so guests can hook
 * traps, use Super() and chain interrupts as on the real system. */
#include "xxemul_atarist_tos.h"
#include <ctype.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

static int stub_address(unsigned call) { return TOS_STUBS + (int)call * 8; }
static uint32_t *reg_d(xxemul_atari *at) { return at->e->m68k.d; }
static uint32_t peek(xxemul_atari *at, uint32_t a, unsigned size) { return atari_peek(at, a, size); }
static void poke(xxemul_atari *at, uint32_t a, unsigned size, uint32_t v) { atari_poke(at, a, size, v); }
static tos_process *current(xxemul_atari *at) { return &at->tos->process[at->tos->current]; }

uint32_t tos_arguments(xxemul_atari *at)
{
    uint32_t sp = at->e->m68k.a[7];
    return peek(at, sp, 2) & 0x2000 ? sp + 6 : at->e->m68k.usp;
}

int tos_guest_string(xxemul_atari *at, uint32_t address, char *text, size_t capacity)
{
    for (size_t i = 0; i < capacity; ++i) {
        const uint8_t *p = atari_memory(at, address + (uint32_t)i, 1, 0);
        if (!p) break;
        text[i] = (char)*p;
        if (!*p) return 1;
    }
    text[capacity - 1] = 0;
    return 0;
}

int tos_wait(xxemul_atari *at, int reason)
{
    at->waiting = (uint8_t)reason;
    return 2;
}

/* --- memory ------------------------------------------------------------------ */

static void block_insert(atari_tos *t, unsigned at, uint32_t address, uint32_t size, int owner)
{
    memmove(&t->block[at + 1], &t->block[at], (t->block_count - at) * sizeof(t->block[0]));
    ++t->block_count;
    t->block[at].address = address;
    t->block[at].size = size;
    t->block[at].owner = owner;
}

static void blocks_merge(atari_tos *t)
{
    unsigned out = 0;
    for (unsigned i = 1; i < t->block_count; ++i) {
        if (t->block[out].owner < 0 && t->block[i].owner < 0) t->block[out].size += t->block[i].size;
        else t->block[++out] = t->block[i];
    }
    if (t->block_count) t->block_count = out + 1;
}

static uint32_t largest_block(const atari_tos *t)
{
    uint32_t size = 0;
    for (unsigned i = 0; i < t->block_count; ++i)
        if (t->block[i].owner < 0 && t->block[i].size > size) size = t->block[i].size;
    return size;
}

uint32_t tos_allocate(xxemul_atari *at, uint32_t size)
{
    atari_tos *t = at->tos;
    size = (size + 1u) & ~1u;
    if (!size || t->block_count >= TOS_BLOCKS - 1) return 0;
    for (unsigned i = 0; i < t->block_count; ++i) {
        tos_block *b = &t->block[i];
        if (b->owner >= 0 || b->size < size) continue;
        if (b->size > size) {
            block_insert(t, i + 1, b->address + size, b->size - size, -1);
            b->size = size;
        }
        b->owner = t->current;
        return b->address;
    }
    return 0;
}

int tos_free(xxemul_atari *at, uint32_t address)
{
    atari_tos *t = at->tos;
    for (unsigned i = 0; i < t->block_count; ++i)
        if (t->block[i].address == address && t->block[i].owner >= 0) {
            t->block[i].owner = -1;
            blocks_merge(t);
            return E_OK;
        }
    return E_IMBA;
}

static int32_t shrink(xxemul_atari *at, uint32_t address, uint32_t size)
{
    atari_tos *t = at->tos;
    for (unsigned i = 0; i < t->block_count; ++i) {
        tos_block *b = &t->block[i];
        if (b->address != address || b->owner < 0) continue;
        if (size > b->size) return E_GSBF;
        size = (size + 1u) & ~1u;
        if (!size || size == b->size) return E_OK;
        if (t->block_count >= TOS_BLOCKS - 1) return E_NSMEM;
        block_insert(t, i + 1, address + size, b->size - size, -1);
        b->size = size;
        blocks_merge(t);
        return E_OK;
    }
    return E_IMBA;
}

/* --- paths and drives ------------------------------------------------------------ */

static xxemul_fat *drive_fat(xxemul_atari *at, unsigned drive)
{
    atari_tos *t = at->tos;
    if (drive > 1 || !at->disk[drive].data) return NULL;
    if (!t->fat[drive]) {
        xx_io_device *io = xx_io_mem_open(at->disk[drive].data, at->disk[drive].size);
        if (!io) return NULL;
        t->fat[drive] = xxemul_fat_open_atari(io, at->disk[drive].writable);
        if (!t->fat[drive]) xx_io_close(io);
    }
    return t->fat[drive];
}

static int drive_exists(xxemul_atari *at, unsigned drive)
{
    return drive < 16 && (at->tos->root[drive] || (drive < 2 && at->disk[drive].data));
}

void tos_drive_exists(xxemul_atari *at, uint32_t *map)
{
    *map = 0;
    for (unsigned i = 0; i < 16; ++i)
        if (drive_exists(at, i)) *map |= 1u << i;
}

static void close_volume(xxemul_atari *at, unsigned drive)
{
    atari_tos *t = at->tos;
    if (!t->fat[drive]) return;
    for (int i = 0; i < TOS_FILES; ++i)
        if (t->file[i].io && t->file[i].drive == (int)drive) {
            xx_io_close(t->file[i].io);
            memset(&t->file[i], 0, sizeof(t->file[i]));
            for (int j = 0; j < TOS_FILES; ++j)
                if (t->file[j].duplicate == i + 1) memset(&t->file[j], 0, sizeof(t->file[j]));
            for (unsigned p = 0; p < TOS_PROCESSES; ++p)
                for (unsigned s = 0; s < 6; ++s)
                    if (t->process[p].standard[s] == i) t->process[p].standard[s] = DEVICE_CON;
        }
    xxemul_fat_close(t->fat[drive]);
    t->fat[drive] = NULL;
}

void atari_tos_disk_changed(xxemul_atari *at, unsigned drive)
{
    if (at->tos) close_volume(at, drive);
}

int atari_tos_mount(xxemul_atari *at, unsigned drive, const char *directory)
{
    char root[2048];
    char *copy;
    if (!xxemul_host_root_path(root, sizeof(root), directory)) return 0;
    copy = malloc(strlen(root) + 1);
    if (!copy) return 0;
    strcpy(copy, root);
    free(at->tos->root[drive]);
    at->tos->root[drive] = copy;
    return 1;
}

/* A guest path as a drive and "\DIR\NAME" ("" is the root); 0: not a path. */
int tos_split_path(xxemul_atari *at, const char *path, unsigned *drive, char *out)
{
    const tos_process *p = current(at);
    size_t used;
    *drive = p->drive;
    if (isalpha((unsigned char)path[0]) && path[1] == ':') {
        *drive = (unsigned)(toupper((unsigned char)path[0]) - 'A');
        path += 2;
    }
    if (*drive > 15) return 0;
    if (*path == '\\' || *path == '/') out[0] = 0;
    else strcpy(out, p->directory[*drive]);
    used = strlen(out);
    while (*path) {
        const char *start;
        size_t length;
        while (*path == '\\' || *path == '/') ++path;
        for (start = path; *path && *path != '\\' && *path != '/'; ++path) {}
        length = (size_t)(path - start);
        if (!length || (length == 1 && start[0] == '.')) continue;
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            while (used && out[--used] != '\\') {}
            out[used] = 0;
            continue;
        }
        if (used + length + 2 > TOS_PATH) return 0;
        out[used++] = '\\';
        while (length--) out[used++] = (char)toupper((unsigned char)*start++);
        out[used] = 0;
    }
    return 1;
}

static int32_t fat_error(uint16_t code)
{
    switch (code) {
        case XXEMUL_FAT_OK: return E_OK;
        case XXEMUL_FAT_ERR_FILE_NOT_FOUND: return E_FILNF;
        case XXEMUL_FAT_ERR_PATH_NOT_FOUND: return E_PTHNF;
        case XXEMUL_FAT_ERR_TOO_MANY_OPEN: return E_NHNDL;
        case XXEMUL_FAT_ERR_INVALID_HANDLE: return E_IHNDL;
        case XXEMUL_FAT_ERR_NO_MORE_FILES: return E_NMFIL;
        default: return E_ACCDN;
    }
}

static void host_time(time_t value, uint16_t *date, uint16_t *time_of_day)
{
    const struct tm *t = localtime(&value);
    *date = *time_of_day = 0;
    if (!t || t->tm_year < 80) return;
    *date = (uint16_t)(((t->tm_year - 80) << 9) | ((t->tm_mon + 1) << 5) | t->tm_mday);
    *time_of_day = (uint16_t)((t->tm_hour << 11) | (t->tm_min << 5) | (t->tm_sec / 2));
}

typedef struct list_context {
    xxemul_atari *at;
    const char *directory;
    tos_entry *entries;
    uint32_t count, capacity;
    uint8_t pattern[11];
    unsigned attributes;
    int failed;
} list_context;

static void list_add(list_context *c, const char *name, uint8_t attributes, uint32_t size, uint16_t date, uint16_t time_of_day)
{
    uint8_t fields[11];
    char *out;
    if (strcmp(name, ".") && strcmp(name, "..")) {
        if (!xxemul_host_dos_short_pattern(name, fields, 0)) return;
    } else {
        memset(fields, ' ', 11);
        memcpy(fields, name, strlen(name));
    }
    for (unsigned i = 0; i < 11; ++i)
        if (c->pattern[i] != '?' && c->pattern[i] != fields[i]) return;
    if ((attributes & 0x16) & ~c->attributes) return; /* hidden, system and folders only on request */
    if (c->count == c->capacity) {
        uint32_t capacity = c->capacity ? c->capacity * 2 : 64;
        tos_entry *entries = realloc(c->entries, capacity * sizeof(*entries));
        if (!entries) {
            c->failed = 1;
            return;
        }
        c->entries = entries;
        c->capacity = capacity;
    }
    out = c->entries[c->count].name;
    if (name[0] == '.') strcpy(out, name);
    else {
        for (unsigned i = 0; i < 8 && fields[i] != ' '; ++i) *out++ = (char)fields[i];
        if (fields[8] != ' ') *out++ = '.';
        for (unsigned i = 8; i < 11 && fields[i] != ' '; ++i) *out++ = (char)fields[i];
        *out = 0;
    }
    c->entries[c->count].attributes = attributes;
    c->entries[c->count].size = size;
    c->entries[c->count].date = date;
    c->entries[c->count++].time = time_of_day;
}

static void list_host(void *context, const char *name, int directory)
{
    list_context *c = (list_context *)context;
    char path[4096];
#if defined(_WIN32)
    struct _stat64 info;
    char guest_name[260];
#else
    struct stat info;
#endif
    uint8_t fields[11];
    uint16_t date = 0, time_of_day = 0, attributes = 0;
#if defined(_WIN32)
    if (!xxemul_host_dos_filename(guest_name, sizeof(guest_name), name)) return;
    const char *entry_name = guest_name;
#else
    const char *entry_name = name;
#endif
    if (!xxemul_host_dos_short_pattern(entry_name, fields, 0)) return;
    if (snprintf(path, sizeof(path), "%s/%s", c->directory, name) >= (int)sizeof(path)) return;
    memset(&info, 0, sizeof(info));
#if defined(_WIN32)
    wchar_t buffer[260];
    wchar_t *wide = xxemul_host_native_path(path, buffer, 260);
    if (wide && _wstat64(wide, &info) == 0) host_time((time_t)info.st_mtime, &date, &time_of_day);
    if (wide != buffer) free(wide);
#else
    if (stat(path, &info) == 0) host_time(info.st_mtime, &date, &time_of_day);
#endif
    if (!xxemul_host_file_dos_attributes(path, &attributes, 0)) attributes = 0;
    list_add(c, entry_name, (uint8_t)((attributes & 0x27) | (directory ? 0x10 : 0)), directory ? 0 : (uint32_t)info.st_size, date, time_of_day);
}

int tos_list(xxemul_atari *at, unsigned drive, const char *directory, const char *pattern, unsigned attributes, tos_entry **entries)
{
    list_context c;
    xxemul_fat *fat;
    *entries = NULL;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.attributes = attributes;
    if (!drive_exists(at, drive)) return E_DRIVE;
    if (!xxemul_host_dos_short_pattern(pattern, c.pattern, 1)) return E_FILNF;
    if (attributes == 8) return 0; /* no volume labels */
    if ((attributes & 0x10) && *directory) {
        list_add(&c, ".", 0x10, 0, 0, 0);
        list_add(&c, "..", 0x10, 0, 0, 0);
    }
    fat = drive_fat(at, drive);
    if (fat) {
        xxemul_fat_dir *dir;
        xxemul_fat_entry entry;
        uint16_t error = xxemul_fat_opendir(fat, directory, &dir);
        if (error) {
            free(c.entries);
            return E_PTHNF;
        }
        while (xxemul_fat_readdir(dir, &entry) == XXEMUL_FAT_OK)
            if (strcmp(entry.name, ".") && strcmp(entry.name, "..") && !(entry.attributes & 8))
                list_add(&c, entry.name, entry.attributes, entry.size, entry.dos_date, entry.dos_time);
        xxemul_fat_closedir(dir);
    } else {
        char host[4096];
        if (!at->tos->root[drive] || xxemul_host_resolve_dos(at->tos->root[drive], directory, host, sizeof(host), 2)) {
            free(c.entries);
            return E_PTHNF;
        }
        c.directory = host;
        xxemul_host_directory_list(host, list_host, &c);
    }
    if (c.failed) {
        free(c.entries);
        return E_NSMEM;
    }
    *entries = c.entries;
    return (int)c.count;
}

/* --- files -------------------------------------------------------------------------- */

static int32_t open_file(xxemul_atari *at, const char *name, int mode, int create)
{
    atari_tos *t = at->tos;
    char path[TOS_PATH], host[4096] = "";
    unsigned drive, slot;
    xx_io_device *io = NULL;
    xxemul_fat *fat;
    if (!strcmp(name, "CON:") || !strcmp(name, "con:")) return DEVICE_CON;
    if (!strcmp(name, "AUX:") || !strcmp(name, "aux:")) return DEVICE_AUX;
    if (!strcmp(name, "PRN:") || !strcmp(name, "prn:")) return DEVICE_PRN;
    if (!tos_split_path(at, name, &drive, path)) return E_PTHNF;
    if (!drive_exists(at, drive)) return E_DRIVE;
    for (slot = 0; slot < TOS_FILES && t->file[slot].references; ++slot) {}
    if (slot == TOS_FILES) return E_NHNDL;
    fat = drive_fat(at, drive);
    if (fat) {
        xxemul_fat_file *file;
        unsigned flags = create ? XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE | XXEMUL_FAT_O_TRUNC
                                : mode == 0 || !xxemul_fat_writable(fat) ? XXEMUL_FAT_O_READ : XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE;
        uint16_t error = xxemul_fat_file_open(fat, path, flags, &file);
        if (error) return fat_error(error);
        io = xxemul_fat_file_as_io(file);
        if (!io) {
            xxemul_fat_file_close(file);
            return E_NSMEM;
        }
        if (create) at->disk[drive].dirty = 1;
    } else {
        uint16_t error;
        if (!t->root[drive]) return E_DRIVE;
        error = xxemul_host_resolve_dos(t->root[drive], path, host, sizeof(host), create);
        if (error) return error == 2 ? E_FILNF : error == 3 ? E_PTHNF : E_ACCDN;
        io = xxemul_host_file_open(host, create ? "w+b" : mode ? "r+b" : "rb");
        if (!io && !create && mode) io = xxemul_host_file_open(host, "rb"); /* read-only: writes fail later */
        if (!io) return create ? E_ACCDN : E_FILNF;
    }
    memset(&t->file[slot], 0, sizeof(t->file[slot]));
    t->file[slot].io = io;
    t->file[slot].references = 1;
    t->file[slot].opened = 1;
    t->file[slot].owner = (int8_t)t->current;
    t->file[slot].drive = (int8_t)drive;
    t->file[slot].mode = (uint8_t)(create ? 2 : mode & 3);
    strcpy(t->file[slot].path, fat ? "" : host);
    return (int32_t)slot;
}

static void release_file(xxemul_atari *at, int target)
{
    tos_file *f;
    if (target < 0 || target >= TOS_FILES) return;
    f = &at->tos->file[target];
    if (!f->references || --f->references) return;
    if (f->io) {
        xx_io_close(f->io);
        if (f->drive >= 0 && f->drive < 2 && f->written) at->disk[f->drive].dirty = 1;
    }
    if (f->duplicate) release_file(at, f->duplicate - 1);
    memset(f, 0, sizeof(*f));
}

/* Fclose of a handle from Fopen, Fcreate or Fdup. */
static void close_handle(xxemul_atari *at, int slot)
{
    if (!at->tos->file[slot].opened) return;
    at->tos->file[slot].opened = 0;
    release_file(at, slot);
}

/* The file (>= 0) or device of a guest handle; E_IHNDL when there is none. */
static int handle_target(xxemul_atari *at, int16_t handle)
{
    int target;
    if (handle >= -3 && handle < 0) return handle;
    if (handle >= 0 && handle < 6) target = current(at)->standard[handle];
    else {
        target = handle - 6;
        if (target >= 0 && target < TOS_FILES) {
            if (!at->tos->file[target].opened) return E_IHNDL;
            if (at->tos->file[target].duplicate) target = at->tos->file[target].duplicate - 1;
        }
    }
    if (handle < -3 || target >= TOS_FILES || (target >= 0 && !at->tos->file[target].io)) return E_IHNDL;
    return target;
}

uint8_t *tos_read_file(xxemul_atari *at, const char *path, uint32_t *size)
{
    int32_t slot = open_file(at, path, 0, 0);
    int64_t length;
    uint8_t *data = NULL;
    if (slot < 0) return NULL;
    length = xx_io_size(at->tos->file[slot].io);
    if (length >= 0 && length < 16 * 1024 * 1024 && (data = malloc((size_t)length + 1)) != NULL) {
        if (xx_io_read(at->tos->file[slot].io, data, (size_t)length) != (ssize_t)length) {
            free(data);
            data = NULL;
        } else *size = (uint32_t)length;
    }
    release_file(at, slot);
    return data;
}

/* --- text screen (VT52) ----------------------------------------------------------------- */

uint32_t tos_screen(xxemul_atari *at) { return peek(at, 0x44e, 4) & 0xffffffu; }

static int screen_planes(const xxemul_atari *at) { return at->tos->rez == 0 ? 4 : at->tos->rez == 1 ? 2 : 1; }
static int screen_stride(const xxemul_atari *at) { return at->tos->rez == 2 ? 80 : 160; }
static int cell_height(const xxemul_atari *at) { return at->tos->rez == 2 ? 16 : 8; }
static int screen_columns(const xxemul_atari *at) { return at->tos->rez == 0 ? 40 : 80; }

static void draw_cell(xxemul_atari *at, int x, int y, uint8_t c, int foreground, int background)
{
    int planes = screen_planes(at), height = cell_height(at), stride = screen_stride(at);
    uint32_t cell = tos_screen(at) + (uint32_t)(y * height * stride + (x >> 1) * 2 * planes + (x & 1));
    uint8_t *screen = atari_memory(at, cell, (uint32_t)((height - 1) * stride + planes * 2 - 1), 1);
    const uint8_t *font = at->e->region_data + (height == 16 ? TOS_FONT16 : TOS_FONT8);
    if (!screen) return;
    for (int row = 0; row < height; ++row) {
        uint8_t bits = font[row * 256 + c];
        for (int p = 0; p < planes; ++p)
            screen[row * stride + p * 2] = (uint8_t)((foreground >> p & 1 ? bits : 0) | (background >> p & 1 ? ~bits : 0));
    }
}

static void cursor_draw(xxemul_atari *at, int shown)
{
    atari_tos *t = at->tos;
    int planes = screen_planes(at), height = cell_height(at), stride = screen_stride(at);
    uint8_t *screen;
    if (shown == t->cursor_drawn) return;
    screen = atari_memory(at, tos_screen(at) + (uint32_t)(t->cursor_y * height * stride + (t->cursor_x >> 1) * 2 * planes + (t->cursor_x & 1)), (uint32_t)((height - 1) * stride + planes * 2 - 1), 1);
    t->cursor_drawn = shown;
    if (!screen) return;
    for (int row = 0; row < height; ++row)
        for (int p = 0; p < planes; ++p) screen[row * stride + p * 2] ^= 0xff;
}

static void clear_cells(xxemul_atari *at, int x0, int x1, int y)
{
    for (int x = x0; x < x1; ++x) draw_cell(at, x, y, ' ', at->tos->foreground, at->tos->background);
}

static void scroll_lines(xxemul_atari *at, int top, int down)
{
    int bytes = cell_height(at) * screen_stride(at);
    uint8_t *screen = atari_memory(at, tos_screen(at), (uint32_t)(bytes * 25), 1);
    if (!screen) return;
    if (down) memmove(screen + (top + 1) * bytes, screen + top * bytes, (size_t)((24 - top) * bytes));
    else memmove(screen + top * bytes, screen + (top + 1) * bytes, (size_t)((24 - top) * bytes));
    clear_cells(at, 0, screen_columns(at), down ? top : 24);
}

static void cursor_down(xxemul_atari *at)
{
    if (at->tos->cursor_y < 24) ++at->tos->cursor_y;
    else scroll_lines(at, 0, 0);
}

static void escape_command(xxemul_atari *at, uint8_t c)
{
    atari_tos *t = at->tos;
    int columns = screen_columns(at);
    switch (c) {
        case 'A': if (t->cursor_y) --t->cursor_y; break;
        case 'B': if (t->cursor_y < 24) ++t->cursor_y; break;
        case 'C': if (t->cursor_x < columns - 1) ++t->cursor_x; break;
        case 'D': if (t->cursor_x) --t->cursor_x; break;
        case 'E':
            for (int y = 0; y < 25; ++y) clear_cells(at, 0, columns, y); /* fall through */
        case 'H': t->cursor_x = t->cursor_y = 0; break;
        case 'I':
            if (t->cursor_y) --t->cursor_y;
            else scroll_lines(at, 0, 1);
            break;
        case 'J':
            clear_cells(at, t->cursor_x, columns, t->cursor_y);
            for (int y = t->cursor_y + 1; y < 25; ++y) clear_cells(at, 0, columns, y);
            break;
        case 'K': clear_cells(at, t->cursor_x, columns, t->cursor_y); break;
        case 'L':
            scroll_lines(at, t->cursor_y, 1);
            t->cursor_x = 0;
            break;
        case 'M':
            scroll_lines(at, t->cursor_y, 0);
            t->cursor_x = 0;
            break;
        case 'Y': case 'b': case 'c': t->escape = c; return;
        case 'd':
            for (int y = 0; y < t->cursor_y; ++y) clear_cells(at, 0, columns, y);
            clear_cells(at, 0, t->cursor_x + 1, t->cursor_y);
            break;
        case 'e': t->cursor_shown = 1; break;
        case 'f': t->cursor_shown = 0; break;
        case 'j': t->saved_x = t->cursor_x; t->saved_y = t->cursor_y; break;
        case 'k': t->cursor_x = t->saved_x; t->cursor_y = t->saved_y; break;
        case 'l':
            clear_cells(at, 0, columns, t->cursor_y);
            t->cursor_x = 0;
            break;
        case 'o': clear_cells(at, 0, t->cursor_x + 1, t->cursor_y); break;
        case 'p': t->inverse = 1; break;
        case 'q': t->inverse = 0; break;
        case 'v': t->wrap = 1; break;
        case 'w': t->wrap = 0; break;
        default: break;
    }
    t->escape = 0;
}

/* The host's copy of the text: VT52 sequences become ANSI ones on a terminal
 * and disappear from a file. */
static void host_text(xxemul_atari *at, const char *text)
{
    xxemul_emit_output(at->e, 1, text, strlen(text));
}

static void host_escape(xxemul_atari *at, uint8_t c)
{
    static const char codes[] = "ABCDEHIJKLMefjklopq";
    static const char *const ansi[] = {"\33[A", "\33[B", "\33[C", "\33[D", "\33[2J\33[H", "\33[H", "\33M", "\33[J", "\33[K", "\33[L", "\33[M", "\33[?25h", "\33[?25l", "\33" "7", "\33" "8",
                                       "\33[2K\r", "\33[1K", "\33[7m", "\33[27m"};
    const char *p = c ? strchr(codes, c) : NULL;
    if (p && xxemul_console_interactive(at->e)) host_text(at, ansi[p - codes]);
}

static void raw_character(xxemul_atari *at, uint8_t c)
{
    atari_tos *t = at->tos;
    int columns = screen_columns(at);
    draw_cell(at, t->cursor_x, t->cursor_y, c, t->inverse ? t->background : t->foreground, t->inverse ? t->foreground : t->background);
    if (t->cursor_x < columns - 1) ++t->cursor_x;
    else if (t->wrap) {
        t->cursor_x = 0;
        cursor_down(at);
    }
}

void tos_console_byte(xxemul_atari *at, uint8_t c)
{
    atari_tos *t = at->tos;
    char text[24];
    int color = at->tos->rez == 0 ? 15 : at->tos->rez == 1 ? 3 : 1;
    cursor_draw(at, 0);
    if (t->escape) {
        switch (t->escape) {
            case 1:
                escape_command(at, c);
                host_escape(at, c);
                break;
            case 'Y':
                t->escape_x = c;
                t->escape = 'y';
                break;
            case 'y':
                t->cursor_y = t->escape_x < 32 ? 0 : t->escape_x - 32 > 24 ? 24 : t->escape_x - 32;
                t->cursor_x = c < 32 ? 0 : c - 32 >= screen_columns(at) ? screen_columns(at) - 1 : c - 32;
                t->escape = 0;
                if (xxemul_console_interactive(at->e)) {
                    snprintf(text, sizeof(text), "\33[%d;%dH", t->cursor_y + 1, t->cursor_x + 1);
                    host_text(at, text);
                }
                break;
            case 'b':
                t->foreground = c & color;
                t->escape = 0;
                break;
            default:
                t->background = c & color;
                t->escape = 0;
                break;
        }
        return;
    }
    switch (c) {
        case 7:
            xxemul_emit_output(at->e, 1, "\a", 1);
            atari_ym_write(at, 0, 0x34);
            atari_ym_write(at, 1, 0);
            atari_ym_write(at, 7, (at->h.ym.reg[7] & 0xc0) | 0x3e);
            atari_ym_write(at, 8, 16);
            atari_ym_write(at, 12, 16);
            atari_ym_write(at, 13, 9);
            return;
        case 8: if (t->cursor_x) --t->cursor_x; break;
        case 9: t->cursor_x = (t->cursor_x | 7) + 1 < screen_columns(at) ? (t->cursor_x | 7) + 1 : screen_columns(at) - 1; break;
        case 10: case 11: case 12: cursor_down(at); break;
        case 13: t->cursor_x = 0; break;
        case 27: t->escape = 1; return;
        default:
            if (c < 32) return;
            raw_character(at, c);
            break;
    }
    if (c == 11 || c == 12) c = 10;
    xxemul_emit_output(at->e, 1, &c, 1);
}

void tos_set_resolution(xxemul_atari *at, int rez)
{
    static const uint16_t colors[16] = {0x777, 0x700, 0x070, 0x770, 0x007, 0x707, 0x077, 0x555, 0x333, 0x733, 0x373, 0x773, 0x337, 0x737, 0x377, 0x000};
    atari_tos *t = at->tos;
    uint8_t *screen, *ram = at->e->region_data, *a = ram + TOS_LINEA;
    int columns;
    if (at->h.mono) rez = 2;
    else if (rez == 2) rez = 1;
    t->rez = rez;
    at->h.resolution = (uint8_t)rez;
    ram[0x44c] = (uint8_t)rez;
    memcpy(at->h.palette, colors, sizeof(colors));
    if (rez == 1) at->h.palette[3] = 0;
    if (rez == 2) at->h.palette[0] = 0x777;
    screen = atari_memory(at, tos_screen(at), 32000, 1);
    if (screen) memset(screen, 0, 32000);
    t->foreground = rez == 0 ? 15 : rez == 1 ? 3 : 1;
    t->background = t->inverse = t->escape = 0;
    t->cursor_x = t->cursor_y = t->cursor_drawn = 0;
    columns = screen_columns(at);
    put16(a - 46, (uint32_t)cell_height(at));
    put16(a - 44, (uint32_t)columns - 1);
    put16(a - 42, 24);
    put16(a - 40, (uint32_t)(cell_height(at) * screen_stride(at)));
    put16(a - 38, 0);
    put16(a - 36, (uint32_t)t->foreground);
    put16(a - 12, (uint32_t)columns * 8);
    put16(a - 4, rez == 2 ? 400 : 200);
    put16(a - 2, (uint32_t)screen_stride(at));
    put16(a, (uint32_t)screen_planes(at));
    put16(a + 2, (uint32_t)screen_stride(at));
    atari_gem_resolution(at);
}

/* --- keyboard ------------------------------------------------------------------------------ */

static const char key_plain[128] = "\0\033" "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0\0\0 ";
static const char key_shift[128] = "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0\0\0 ";

static void keys_initialize(uint8_t *tables)
{
    static const char keypad[] = {0x4a, '-', 0x4e, '+', 0x53, 127, 0x63, '(', 0x64, ')', 0x65, '/', 0x66, '*', 0x67, '7', 0x68, '8', 0x69, '9',
                                  0x6a, '4', 0x6b, '5', 0x6c, '6', 0x6d, '1', 0x6e, '2', 0x6f, '3', 0x70, '0', 0x71, '.', 0x72, 13, 0x60, '\\'};
    memcpy(tables, key_plain, 128);
    memcpy(tables + 128, key_shift, 128);
    for (unsigned i = 0; i < sizeof(keypad); i += 2) tables[(uint8_t)keypad[i]] = tables[128 + (uint8_t)keypad[i]] = (uint8_t)keypad[i + 1];
    memcpy(tables + 256, tables, 128);
    for (unsigned i = 256; i < 384; ++i)
        if (tables[i] >= 'a' && tables[i] <= 'z') tables[i] = (uint8_t)(tables[i] - 32);
}

static void key_store(xxemul_atari *at, uint32_t key)
{
    uint8_t *rec = at->e->region_data + TOS_IOREC + 14;
    uint32_t size = get16(rec + 4), tail = get16(rec + 8) + 4;
    if (tail >= size) tail = 0;
    if (tail == get16(rec + 6)) return;
    poke(at, get32(rec) + tail, 4, key);
    put16(rec + 8, tail);
}

int tos_key_ready(xxemul_atari *at)
{
    const uint8_t *rec = at->e->region_data + TOS_IOREC + 14;
    return get16(rec + 6) != get16(rec + 8);
}

int tos_key_read(xxemul_atari *at, uint32_t *key)
{
    uint8_t *rec = at->e->region_data + TOS_IOREC + 14;
    uint32_t head = get16(rec + 6);
    if (head == get16(rec + 8)) return 0;
    head += 4;
    if (head >= get16(rec + 4)) head = 0;
    *key = peek(at, get32(rec) + head, 4);
    if (!(at->e->region_data[0x484] & 8)) *key &= 0xffffffu;
    put16(rec + 6, head);
    return 1;
}

static int console_ended(const xxemul_atari *at)
{
    return at->e->console_mode == XXEMUL_CONSOLE_ENDED && !at->e->key_count && atari_ikbd_idle(at);
}

int tos_key_wait(xxemul_atari *at, uint32_t *key)
{
    if (tos_key_read(at, key)) return 1;
    if (console_ended(at)) {
        *key = 0x2c001a; /* Ctrl+Z */
        return 1;
    }
    tos_wait(at, 1);
    return 0;
}

static void key_pressed(xxemul_atari *at, uint8_t scan)
{
    atari_tos *t = at->tos;
    uint32_t tables = TOS_KEYTBL, key;
    uint8_t c;
    if (scan >= 0x3b && scan <= 0x44 && t->shift & 3) { /* shifted function keys have codes of their own */
        scan = (uint8_t)(scan + 0x19);
        c = 0;
    } else {
        tables = peek(at, TOS_KEYTBL + (t->shift & 3 ? 4 : t->shift & 16 ? 8 : 0), 4);
        c = (uint8_t)peek(at, tables + scan, 1);
        if (t->shift & 8) { /* Alt */
            if (scan >= 2 && scan <= 13) {
                scan = (uint8_t)(scan + 0x76);
                c = 0;
            } else if (isalpha(c)) c = 0;
        } else if (t->shift & 4) {
            if (scan == 0x4b) scan = 0x73;
            else if (scan == 0x4d) scan = 0x74;
            else if (scan == 0x47) scan = 0x77;
            else if (c == '2') c = 0;
            else if (c == '6') c = 0x1e;
            else if (c == '-') c = 0x1f;
            else if (c == 13) c = 10;
            else c &= 0x1f;
        }
    }
    key = ((uint32_t)t->shift << 24) | ((uint32_t)scan << 16) | c;
    key_store(at, key);
    t->repeat_key = key;
    t->repeat_count = t->repeat_delay * 4;
}

static void key_byte(xxemul_atari *at, uint8_t byte)
{
    static const uint8_t modifiers[][2] = {{0x2a, 2}, {0x36, 1}, {0x1d, 4}, {0x38, 8}};
    atari_tos *t = at->tos;
    uint8_t scan = byte & 0x7f;
    for (unsigned i = 0; i < 4; ++i)
        if (modifiers[i][0] == scan) {
            t->shift = (uint8_t)(byte & 0x80 ? t->shift & ~modifiers[i][1] : t->shift | modifiers[i][1]);
            t->repeat_key = 0;
            goto done;
        }
    if (byte & 0x80) {
        if (scan == (t->repeat_key >> 16 & 0x7f) || t->repeat_key) t->repeat_key = 0;
        if (scan == 0x47) t->shift &= (uint8_t)~0x20;
        return;
    }
    if (scan == 0x3a) t->shift ^= 16;
    else key_pressed(at, scan);
done:
    at->e->region_data[0xe1b] = t->shift;
}

/* A byte from the keyboard processor. Returns through D0 whether the handler
 * in A1 has a packet to take from A0. */
static int ikbd_interrupt(xxemul_atari *at)
{
    static const uint8_t sizes[] = {8, 6, 3, 3, 3, 3, 7, 3, 2, 2}; /* F6-FF */
    static const uint8_t vectors[] = {12, 16, 16, 16, 16, 16, 20, 24, 24, 24};
    atari_tos *t = at->tos;
    uint32_t byte = 0;
    reg_d(at)[0] = 0;
    if (!at->h.kbd_full) return 1;
    (void)xxemul_atari_read(at->e, 0xfffc02, 1, &byte);
    if (!t->packet_size && byte < 0xf6) {
        key_byte(at, (uint8_t)byte);
        return 1;
    }
    if (!t->packet_size) t->packet_need = sizes[byte - 0xf6];
    t->packet[t->packet_size++] = (uint8_t)byte;
    if (t->packet_size < t->packet_need) return 1;
    t->packet_size = 0;
    {
        unsigned kind = t->packet[0] - 0xf6u, vector = vectors[kind];
        uint32_t address = TOS_PACKET;
        /* Mouse handlers take the whole packet; status and clock ones start behind the header. */
        memcpy(at->e->region_data + TOS_PACKET, t->packet, 8);
        if (kind == 0 || kind == 6) ++address;
        if (kind == 8 || kind == 9) { /* one joystick: the handler expects both */
            uint8_t *p = at->e->region_data + TOS_PACKET;
            t->joystick[kind - 8] = t->packet[1];
            p[1] = t->joystick[0];
            p[2] = t->joystick[1];
        }
        at->e->m68k.a[0] = address;
        at->e->m68k.a[1] = peek(at, TOS_KBDV + vector, 4);
        reg_d(at)[0] = at->e->m68k.a[1] != 0;
    }
    return 1;
}

void tos_mouse_packet(xxemul_atari *at, uint32_t packet)
{
    const uint8_t *p = atari_memory(at, packet, 3, 0);
    if (p && (p[0] & 0xfc) == 0xf8) atari_gem_mouse(at, (int8_t)p[1], (int8_t)p[2], ((p[0] >> 1) & 1) | ((p[0] & 1) << 1));
}

static void sound_step(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    if (t->sound_delay) {
        --t->sound_delay;
        return;
    }
    for (unsigned guard = 0; t->sound && guard < 256; ++guard) {
        uint8_t command = (uint8_t)peek(at, t->sound++, 1);
        if (command < 0x10) {
            uint8_t value = (uint8_t)peek(at, t->sound++, 1);
            if (command == 7) value = (uint8_t)((value & 0x3f) | (at->h.ym.reg[7] & 0xc0));
            atari_ym_write(at, command, value);
        } else if (command == 0x80) t->sound_value = (uint8_t)peek(at, t->sound++, 1);
        else if (command == 0x81) {
            uint8_t reg = (uint8_t)peek(at, t->sound, 1), step = (uint8_t)peek(at, t->sound + 1, 1), end = (uint8_t)peek(at, t->sound + 2, 1);
            t->sound_value = (uint8_t)(t->sound_value + step);
            atari_ym_write(at, reg, t->sound_value);
            if (t->sound_value == end) t->sound += 3;
            else --t->sound;
            return;
        } else {
            t->sound_delay = (uint8_t)peek(at, t->sound++, 1);
            if (!t->sound_delay) t->sound = 0;
            return;
        }
    }
}

/* Timer C, 200 Hz: D0 asks for the 50 Hz handler. */
static int timer_interrupt(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    if (t->repeat_key && at->e->region_data[0x484] & 2 && !--t->repeat_count) {
        key_store(at, t->repeat_key);
        t->repeat_count = t->repeat_rate * 4;
    }
    reg_d(at)[0] = !(++t->tick & 3);
    if (reg_d(at)[0]) sound_step(at);
    return 1;
}

static int vbl_interrupt(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    uint8_t *ram = at->e->region_data;
    uint32_t value;
    put32(ram + 0x466, get32(ram + 0x466) + 1); /* frclock */
    if ((int16_t)get16(ram + 0x452) <= 0) {
        reg_d(at)[0] = 0;
        return 1;
    }
    put32(ram + 0x462, get32(ram + 0x462) + 1); /* vbclock */
    value = get32(ram + 0x45a);
    if (value) { /* colorptr */
        for (unsigned i = 0; i < 16; ++i) at->h.palette[i] = (uint16_t)(peek(at, value + i * 2, 2) & 0x777);
        put32(ram + 0x45a, 0);
    }
    value = get32(ram + 0x45e);
    if (value) { /* screenpt */
        put32(ram + 0x44e, value);
        at->h.video_base = value & 0xffff00;
        at->h.video_counter = at->h.video_base;
        put32(ram + 0x45e, 0);
    }
    if (t->cursor_shown && t->cursor_flags & 1) {
        if (++t->blink >= t->blink_rate) {
            t->blink = 0;
            cursor_draw(at, !t->cursor_drawn);
        }
    } else cursor_draw(at, t->cursor_shown);
    atari_gem_vbl(at);
    reg_d(at)[0] = 1;
    return 1;
}

/* --- processes --------------------------------------------------------------------------------- */

static void enter_user(xxemul_atari *at, uint32_t pc, uint32_t sp)
{
    xxemul_m68k_state *r = &at->e->m68k;
    r->ssp = r->a[7];
    memset(r->d, 0, sizeof(r->d));
    memset(r->a, 0, sizeof(r->a));
    r->usp = r->a[7] = sp;
    r->sr = 0x0300;
    r->pc = pc;
}

/* A basepage in a block of its own; the address or an error. */
static int32_t create_basepage(xxemul_atari *at, uint32_t need, uint32_t tail, uint32_t environment)
{
    atari_tos *t = at->tos;
    const tos_process *parent = current(at);
    uint32_t source = environment ? environment : peek(at, parent->basepage + 44, 4), size = 0, env, tpa, bp;
    uint8_t *p;
    while (size < 32768 && atari_memory(at, source + size, 2, 0) && peek(at, source + size, 2)) ++size;
    size = (size + 3) & ~1u;
    env = tos_allocate(at, size);
    if (!env) return E_NSMEM;
    for (uint32_t i = 0; i < size; ++i) poke(at, env + i, 1, i + 2 < size ? peek(at, source + i, 1) : 0);
    tpa = largest_block(t);
    if (tpa < need + 256 + 512) {
        tos_free(at, env);
        return E_NSMEM;
    }
    bp = tos_allocate(at, tpa);
    if (!bp) {
        tos_free(at, env);
        return E_NSMEM;
    }
    p = at->e->region_data + bp;
    memset(p, 0, 256);
    put32(p, bp);
    put32(p + 4, bp + tpa);
    put32(p + 32, bp + 128);
    put32(p + 36, parent->basepage);
    put32(p + 44, env);
    if (tail) {
        uint32_t length = peek(at, tail, 1);
        if (length > 125 && length != 127) length = 125;
        for (uint32_t i = 0; i < 126 && i <= (length == 127 ? 125 : length); ++i) p[128 + i] = (uint8_t)peek(at, tail + i, 1);
    }
    return (int32_t)bp;
}

/* Starts the program at a basepage as a child of the current process. */
static int32_t launch(xxemul_atari *at, uint32_t basepage, int loaded)
{
    atari_tos *t = at->tos;
    int slot;
    tos_process *child, *parent = current(at);
    uint8_t *p = atari_memory(at, basepage, 256, 1);
    uint32_t top, text, args;
    if (!p) return E_IMBA;
    for (slot = 1; slot < TOS_PROCESSES && t->process[slot].used; ++slot) {}
    if (slot == TOS_PROCESSES) return E_NSMEM;
    child = &t->process[slot];
    memcpy(child, parent, sizeof(*child));
    child->used = 1;
    child->parent = t->current;
    child->loaded = loaded;
    child->basepage = basepage;
    child->dta = basepage + 128;
    child->exit_code = 0;
    child->caller = at->e->m68k;
    child->caller_pc = at->e->m68k.pc;
    for (unsigned i = 0; i < 6; ++i)
        if (child->standard[i] >= 0) ++t->file[child->standard[i]].references;
    for (unsigned i = 0; i < t->block_count; ++i)
        if (loaded && (t->block[i].address == basepage || t->block[i].address == get32(p + 44)) && t->block[i].owner >= 0) t->block[i].owner = slot;
    top = get32(p + 4);
    text = get32(p + 8);
    put32(p + 36, parent->basepage);
    args = top - 8;
    poke(at, args, 4, 0);
    poke(at, args + 4, 4, basepage);
    t->current = slot;
    enter_user(at, text, args);
    at->e->m68k.a[5] = get32(p + 16);
    at->e->m68k.a[4] = get32(p + 24);
    return E_OK;
}

int32_t tos_execute(xxemul_atari *at, int mode, const char *path, uint32_t tail, uint32_t environment)
{
    uint8_t *image;
    uint32_t size, need;
    int32_t bp;
    if (mode != 0 && mode != 3) return E_CTRL;
    if (at->image && !strcmp(path, at->tos->name)) { /* the program given by the host, whatever its name is there */
        image = malloc(at->image_size);
        if (!image) return E_NSMEM;
        memcpy(image, at->image, at->image_size);
        size = (uint32_t)at->image_size;
    } else {
        char name[TOS_PATH];
        unsigned drive;
        tos_entry *entries;
        image = tos_read_file(at, path, &size);
        if (!image) {
            char *last;
            int count;
            if (!tos_split_path(at, path, &drive, name) || !(last = strrchr(name, '\\'))) return E_PTHNF;
            *last = 0;
            count = tos_list(at, drive, name, last + 1, 0x7, &entries);
            free(entries);
            return count < 0 ? count : E_FILNF;
        }
    }
    need = atari_program_size(image, size);
    if (!need) {
        free(image);
        return E_PLFMT;
    }
    bp = create_basepage(at, need, tail, environment);
    if (bp > 0) {
        if (!atari_program_load(at, (uint32_t)bp, image, size, !at->e->m68k_labels)) {
            tos_free(at, peek(at, (uint32_t)bp + 44, 4));
            tos_free(at, (uint32_t)bp);
            bp = E_PLFMT;
        } else if (mode == 0) {
            int32_t status = launch(at, (uint32_t)bp, 1);
            if (status) {
                tos_free(at, peek(at, (uint32_t)bp + 44, 4));
                tos_free(at, (uint32_t)bp);
                bp = status;
            }
        }
    }
    free(image);
    return bp;
}

static void leave_process(xxemul_atari *at, int keep)
{
    atari_tos *t = at->tos;
    int slot = t->current;
    tos_process *p = &t->process[slot];
    if (!slot) return;
    atari_gem_terminate(at, slot);
    for (unsigned i = 0; i < 6; ++i) release_file(at, p->standard[i]);
    for (int i = 0; i < TOS_FILES; ++i)
        if (t->file[i].opened && t->file[i].owner == slot) close_handle(at, i);
    for (unsigned i = 0; i < t->block_count; ++i)
        if (t->block[i].owner == slot) t->block[i].owner = keep ? 0 : p->loaded || t->block[i].address != p->basepage ? -1 : p->parent;
    blocks_merge(t);
    t->current = p->parent;
    p->used = 0;
    at->e->m68k = p->caller;
    at->e->m68k.pc = p->caller_pc + 2; /* the RTE of the Pexec stub */
    reg_d(at)[0] = (uint32_t)p->exit_code;
}

static int terminate(xxemul_atari *at, int code)
{
    if (!at->tos->current) {
        at->exit_code = code & 0xffff;
        return 1;
    }
    current(at)->exit_code = code & 0xffff;
    /* etv_term first, in the stub */
    at->e->m68k.pc = (uint32_t)stub_address(CALL_TERMINATE);
    return 1;
}

/* The program a user would click, in the main directory or else in a folder. */
static void find_program(xxemul_atari *at)
{
    static const char *const patterns[] = {"*.PRG", "*.APP", "*.TOS", "*.TTP"};
    atari_tos *t = at->tos;
    tos_entry *folders = NULL;
    int folder_count = tos_list(at, 0, "", "*.*", 0x10, &folders);
    for (int folder = -1; folder < folder_count && !t->name[0]; ++folder) {
        char directory[20] = "";
        if (folder >= 0) {
            if (!(folders[folder].attributes & 0x10) || !strcmp(folders[folder].name, "AUTO")) continue;
            snprintf(directory, sizeof(directory), "\\%s", folders[folder].name);
        }
        for (unsigned i = 0; i < 4 && !t->name[0]; ++i) {
            tos_entry *entries;
            if (tos_list(at, 0, directory, patterns[i], 0, &entries) > 0) {
                snprintf(t->name, sizeof(t->name), "A:%s\\%s", directory, entries[0].name);
                strcpy(current(at)->directory[0], directory);
            }
            free(entries);
        }
    }
    free(folders);
}

/* What runs after a boot, one after the other; the stub calls it in a loop. */
static int shell(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    int32_t status;
    char name[TOS_PATH];
    if (t->stage == 0) {
        uint8_t *boot = at->disk[0].data;
        t->stage = 1;
        if (at->kind == XXEMUL_ATARI_DISK) {
            uint32_t sum = 0;
            for (unsigned i = 0; i < 512; i += 2) sum += get16(boot + i);
            for (tos_entry *entries = NULL;;) {
                int count = tos_list(at, 0, "\\AUTO", "*.PRG", 0, &entries);
                for (int i = 0; i < count && t->boot_count < 16; ++i) strcpy(t->boot_entry[t->boot_count++], entries[i].name);
                free(entries);
                break;
            }
            if ((sum & 0xffff) == 0x1234) {
                uint32_t sp = at->e->m68k.a[7] - 4, buffer = TOS_GEM + 0x8000;
                memcpy(at->e->region_data + buffer, boot, 512);
                poke(at, sp, 4, at->e->m68k.pc + 2);
                poke(at, 0x4c6, 4, buffer);
                at->e->m68k.a[7] = at->e->m68k.ssp = sp;
                at->e->m68k.pc = buffer;
                memset(at->e->m68k.d, 0, sizeof(at->e->m68k.d));
                at->e->m68k.d[7] = 0;
                return 1;
            }
        }
        return 1;
    }
    if (t->stage == 1) {
        if (t->boot_next < t->boot_count) {
            snprintf(name, sizeof(name), "A:\\AUTO\\%s", t->boot_entry[t->boot_next++]);
            (void)tos_execute(at, 0, name, 0, 0);
            return 1;
        }
        t->stage = 2;
        if (!t->name[0] && at->kind == XXEMUL_ATARI_DISK) { /* the program a user would click */
            find_program(at);
            if (!t->name[0]) {
                if (t->boot_count) at->exit_code = 0;
                else atari_fail(at, XXEMUL_STATUS_INVALID_IMAGE, "Atari ST: the disk has no program to start; it may need a TOS ROM");
                return 1;
            }
        }
        poke(at, TOS_GEM + 0x8200, 1, (uint32_t)strlen(t->tail));
        for (unsigned i = 0; i <= strlen(t->tail) && i < 126; ++i) poke(at, TOS_GEM + 0x8201 + i, 1, t->tail[i] ? (uint8_t)t->tail[i] : 13);
        atari_gem_program(at, t->name);
        status = tos_execute(at, 0, t->name, TOS_GEM + 0x8200, 0);
        if (status < 0) {
            char message[160];
            snprintf(message, sizeof(message), "Atari ST: the program did not start (GEMDOS error %d)", (int)status);
            atari_fail(at, status == E_NSMEM ? XXEMUL_STATUS_OUT_OF_MEMORY : XXEMUL_STATUS_INVALID_IMAGE, message);
        }
        return 1;
    }
    at->exit_code = (int)(reg_d(at)[0] & 0xffff);
    return 1;
}

/* --- GEMDOS --------------------------------------------------------------------------------------- */

static void output_device(xxemul_atari *at, int target, uint8_t c)
{
    if (target == DEVICE_CON) tos_console_byte(at, c);
    else if (target >= 0 && at->tos->file[target].io) {
        (void)xx_io_write(at->tos->file[target].io, &c, 1);
        at->tos->file[target].written = 1;
    }
}

/* One character of standard input: 1 done, 2 wait, 0 end of a file. */
static int input_character(xxemul_atari *at, uint32_t *key)
{
    int target = current(at)->standard[0];
    if (target >= 0) {
        uint8_t c;
        if (xx_io_read(at->tos->file[target].io, &c, 1) != 1) return 0;
        *key = c;
        return 1;
    }
    return tos_key_wait(at, key) ? 1 : 2;
}

/* Cconrs and Fread of the console: a line with Backspace, Ctrl+U and Ctrl+C. */
static int edit_line(xxemul_atari *at, int limit)
{
    atari_tos *t = at->tos;
    if (!t->line_active) {
        t->line_active = 1;
        t->line_size = 0;
    }
    if (limit > 255) limit = 255;
    for (;;) {
        uint32_t key;
        uint8_t c;
        if (console_ended(at) && !tos_key_ready(at)) break;
        if (!tos_key_wait(at, &key)) return 2;
        c = (uint8_t)key;
        if (c == 3) {
            t->line_active = 0;
            (void)terminate(at, -32);
            return 3;
        }
        if (c == 13 || c == 10) break;
        if (c == 8 || c == 127) {
            if (t->line_size) {
                --t->line_size;
                tos_console_byte(at, 8);
                tos_console_byte(at, ' ');
                tos_console_byte(at, 8);
            }
        } else if (c == 21 || c == 24) {
            while (t->line_size) {
                --t->line_size;
                tos_console_byte(at, 8);
                tos_console_byte(at, ' ');
                tos_console_byte(at, 8);
            }
        } else if (c && t->line_size < limit) {
            t->line[t->line_size++] = c;
            tos_console_byte(at, c);
            if (t->line_size == limit) break;
        }
    }
    t->line_active = 0;
    return 1;
}

static uint32_t file_result(int64_t value) { return (uint32_t)(int32_t)value; }

static time_t guest_now(xxemul_atari *at) { return (time_t)(time(NULL) + at->tos->time_offset); }

/* A new date (year from 1980, month, day) or time of day; the other one stays. */
static int set_clock(xxemul_atari *at, int date, int time_of_day)
{
    time_t now = guest_now(at), wanted;
    struct tm set = *localtime(&now);
    if (date >= 0) {
        set.tm_year = 80 + (date >> 9 & 127);
        set.tm_mon = (date >> 5 & 15) - 1;
        set.tm_mday = date & 31;
        if (set.tm_mon < 0 || set.tm_mon > 11 || !set.tm_mday) return 0;
    }
    if (time_of_day >= 0) {
        set.tm_hour = time_of_day >> 11 & 31;
        set.tm_min = time_of_day >> 5 & 63;
        set.tm_sec = (time_of_day & 31) * 2;
        if (set.tm_hour > 23 || set.tm_min > 59 || set.tm_sec > 59) return 0;
    }
    set.tm_isdst = -1;
    wanted = mktime(&set);
    if (wanted == (time_t)-1) return 0;
    at->tos->time_offset = (int64_t)wanted - (int64_t)time(NULL);
    return 1;
}

static int32_t search_next(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    uint8_t *dta = atari_memory(at, current(at)->dta, 44, 1);
    tos_search *s;
    const tos_entry *entry;
    if (!dta) return E_IMBA;
    s = &t->search[dta[4] % TOS_SEARCHES];
    if (get32(dta) != s->serial || !s->serial || s->next >= s->count) return E_NMFIL;
    entry = &s->entries[s->next++];
    dta[21] = entry->attributes;
    put16(dta + 22, entry->time);
    put16(dta + 24, entry->date);
    put32(dta + 26, entry->size);
    memset(dta + 30, 0, 14);
    memcpy(dta + 30, entry->name, strlen(entry->name));
    return E_OK;
}

static int32_t search_first(xxemul_atari *at, const char *name, unsigned attributes)
{
    atari_tos *t = at->tos;
    uint8_t *dta = atari_memory(at, current(at)->dta, 44, 1);
    char path[TOS_PATH], *last;
    unsigned drive, slot = 0;
    tos_entry *entries;
    int count;
    if (!dta) return E_IMBA;
    if (!tos_split_path(at, name, &drive, path)) return E_PTHNF;
    last = strrchr(path, '\\');
    if (!last) return E_FILNF;
    *last = 0;
    count = tos_list(at, drive, path, last + 1, attributes, &entries);
    if (count < 0) return count;
    for (unsigned i = 1; i < TOS_SEARCHES; ++i) /* the oldest */
        if (t->search[i].serial < t->search[slot].serial) slot = i;
    free(t->search[slot].entries);
    t->search[slot].entries = entries;
    t->search[slot].count = (uint32_t)count;
    t->search[slot].next = 0;
    t->search[slot].serial = ++t->search_serial;
    memset(dta, 0, 44);
    put32(dta, t->search[slot].serial);
    dta[4] = (uint8_t)slot;
    return count ? search_next(at) : E_FILNF;
}

/* Changes of the directory tree: Dcreate, Ddelete, Fdelete, Frename. */
static int32_t change_entry(xxemul_atari *at, unsigned function, const char *name, const char *other)
{
    char path[TOS_PATH], target[TOS_PATH], host[4096], host_target[4096];
    unsigned drive, target_drive = 0;
    xxemul_fat *fat;
    uint16_t error;
    int kind;
    if (!tos_split_path(at, name, &drive, path) || (other && !tos_split_path(at, other, &target_drive, target))) return E_PTHNF;
    if (!drive_exists(at, drive)) return E_DRIVE;
    if (other && drive != target_drive) return -48; /* ENSAME */
    fat = drive_fat(at, drive);
    if (fat) {
        error = function == 0x39 ? xxemul_fat_mkdir(fat, path) : function == 0x3a ? xxemul_fat_rmdir(fat, path) : function == 0x41 ? xxemul_fat_unlink(fat, path) : xxemul_fat_rename(fat, path, target);
        if (!error) at->disk[drive].dirty = 1;
        return fat_error(error);
    }
    if (!at->tos->root[drive]) return E_DRIVE;
    error = xxemul_host_resolve_dos(at->tos->root[drive], path, host, sizeof(host), function == 0x39 ? 1 : XXEMUL_HOST_RESOLVE_ENTRY);
    if (error) return error == 2 ? (function == 0x3a ? E_PTHNF : E_FILNF) : error == 3 ? E_PTHNF : E_ACCDN;
    kind = xxemul_host_path_kind(host);
    switch (function) {
        case 0x39: return kind == 0 && xxemul_host_directory_create(host) ? E_OK : E_ACCDN;
        case 0x3a: return kind == 2 && xxemul_host_directory_remove(host) ? E_OK : kind == 2 ? E_ACCDN : E_PTHNF;
        case 0x41: return kind == 1 && xxemul_host_file_remove(host) ? E_OK : E_ACCDN;
        default:
            error = xxemul_host_resolve_dos(at->tos->root[drive], target, host_target, sizeof(host_target), 1);
            if (error) return error == 3 ? E_PTHNF : E_ACCDN;
            if (xxemul_host_path_kind(host_target) != 0) return E_ACCDN;
            return xxemul_host_file_rename(host, host_target) ? E_OK : E_ACCDN;
    }
}

static int32_t file_attributes(xxemul_atari *at, const char *name, int set, uint16_t value)
{
    char path[TOS_PATH], host[4096];
    unsigned drive;
    xxemul_fat *fat;
    uint16_t error;
    if (!tos_split_path(at, name, &drive, path)) return E_PTHNF;
    if (!drive_exists(at, drive)) return E_DRIVE;
    fat = drive_fat(at, drive);
    if (fat) {
        error = set ? xxemul_fat_set_attributes(fat, path, value) : xxemul_fat_get_attributes(fat, path, &value);
        if (set && !error) at->disk[drive].dirty = 1;
        return error ? fat_error(error) : value;
    }
    if (!at->tos->root[drive]) return E_DRIVE;
    error = xxemul_host_resolve_dos(at->tos->root[drive], path, host, sizeof(host), XXEMUL_HOST_RESOLVE_ENTRY);
    if (error) return error == 2 ? E_FILNF : error == 3 ? E_PTHNF : E_ACCDN;
    return xxemul_host_file_dos_attributes(host, &value, set) ? value & 0x37 : E_ACCDN;
}

static int super_call(xxemul_atari *at, uint32_t args)
{
    xxemul_m68k_state *r = &at->e->m68k;
    uint32_t parameter = peek(at, args + 2, 4), sp = r->a[7], sr = peek(at, sp, 2), pc = peek(at, sp + 2, 4), to;
    int super = !!(sr & 0x2000);
    if (parameter == 1) {
        r->d[0] = super ? 0xffffffffu : 0;
        return 1;
    }
    if (!super) { /* continue in supervisor mode, on the user stack when none is given */
        to = parameter ? parameter : r->usp;
        r->d[0] = sp + 6;
        sr |= 0x2000;
    } else {
        to = parameter ? parameter : sp + 6;
        r->d[0] = sp + 6;
        if (parameter) {
            r->usp = sp + 6;
            sr &= ~0x2000u;
        }
    }
    to -= 6;
    if ((to & 1) || !atari_memory(at, to, 6, 1)) {
        atari_fail(at, XXEMUL_STATUS_ADDRESS_FAULT, "Atari ST: Super() with an invalid stack");
        return 1;
    }
    poke(at, to, 2, sr);
    poke(at, to + 2, 4, pc);
    r->a[7] = r->ssp = to;
    return 1;
}

static int gemdos(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    tos_process *p = current(at);
    uint32_t args = tos_arguments(at), *d0 = &reg_d(at)[0], key, address;
    unsigned function = peek(at, args, 2);
    uint32_t w1 = peek(at, args + 2, 2), l1 = peek(at, args + 2, 4);
    char name[TOS_PATH], other[TOS_PATH];
    int result, target;
    switch (function) {
        case 0x00: return terminate(at, 0);
        case 0x4c: return terminate(at, (int)w1);
        case 0x31:
            shrink(at, p->basepage, l1);
            p->exit_code = (int)peek(at, args + 6, 2);
            leave_process(at, 1);
            return 1;
        case 0x01: case 0x08: case 0x07:
            result = input_character(at, &key);
            if (result == 2) return 2;
            *d0 = result ? key & 0xffffffu : 0x1a;
            if (function != 7 && (uint8_t)key == 3 && result) return terminate(at, -32);
            if (function == 1 && result) tos_console_byte(at, (uint8_t)key);
            return 1;
        case 0x02: output_device(at, p->standard[1], (uint8_t)w1); return 1;
        case 0x03: *d0 = 0; return 1;
        case 0x04: case 0x05:
            output_device(at, p->standard[function == 4 ? 2 : 3], (uint8_t)w1);
            *d0 = 0xffffffffu;
            return 1;
        case 0x06:
            if ((w1 & 0xff) != 0xff) output_device(at, p->standard[1], (uint8_t)w1);
            else if (p->standard[0] >= 0) *d0 = input_character(at, &key) == 1 ? key : 0;
            else *d0 = tos_key_read(at, &key) ? key : 0;
            return 1;
        case 0x09:
            for (address = l1; atari_memory(at, address, 1, 0) && address - l1 < 0x100000; ++address) {
                uint8_t c = (uint8_t)peek(at, address, 1);
                if (!c) break;
                output_device(at, p->standard[1], c);
            }
            *d0 = address - l1;
            return 1;
        case 0x0a: {
            int limit = (int)peek(at, l1, 1);
            if (p->standard[0] >= 0) {
                int size = 0;
                while (size < limit && input_character(at, &key) == 1 && (uint8_t)key != 10)
                    if ((uint8_t)key != 13) poke(at, l1 + 2 + (uint32_t)size++, 1, key);
                poke(at, l1 + 1, 1, (uint32_t)size);
                return 1;
            }
            result = edit_line(at, limit);
            if (result != 1) return result == 2 ? 2 : 1;
            for (int i = 0; i < t->line_size; ++i) poke(at, l1 + 2 + (uint32_t)i, 1, t->line[i]);
            if (t->line_size < limit) poke(at, l1 + 2 + (uint32_t)t->line_size, 1, 0);
            poke(at, l1 + 1, 1, (uint32_t)t->line_size);
            tos_console_byte(at, 13);
            *d0 = 0;
            return 1;
        }
        case 0x0b: *d0 = p->standard[0] >= 0 || tos_key_ready(at) ? 0xffffffffu : 0; return 1;
        case 0x0e:
            tos_drive_exists(at, &address);
            if (w1 < 16) p->drive = (uint8_t)w1;
            *d0 = address;
            return 1;
        case 0x10: case 0x11: case 0x13: *d0 = 0xffffffffu; return 1;
        case 0x12: *d0 = 0; return 1;
        case 0x19: *d0 = p->drive; return 1;
        case 0x1a:
            p->dta = l1;
            poke(at, p->basepage + 32, 4, l1);
            return 1;
        case 0x20: return super_call(at, args);
        case 0x2a: case 0x2c: {
            uint16_t date, time_of_day;
            host_time(guest_now(at), &date, &time_of_day);
            *d0 = function == 0x2a ? date : time_of_day;
            return 1;
        }
        case 0x2b: case 0x2d: /* the host's clock stays */
            *d0 = set_clock(at, function == 0x2b ? (int)w1 : -1, function == 0x2d ? (int)w1 : -1) ? 0 : 0xffffffffu;
            return 1;
        case 0x2f: *d0 = p->dta; return 1;
        case 0x30: *d0 = 0x1500; return 1;       /* GEMDOS 0.21 of TOS 1.04 */
        case 0x36: {
            unsigned drive = peek(at, args + 6, 2) ? peek(at, args + 6, 2) - 1u : p->drive;
            uint32_t clusters = 0, total = 0, bytes = 1024;
            uint64_t unused;
            xxemul_fat *fat;
            if (!drive_exists(at, drive)) {
                *d0 = (uint32_t)E_DRIVE;
                return 1;
            }
            fat = drive_fat(at, drive);
            if (fat) (void)xxemul_fat_space(fat, &unused, NULL, &bytes, &clusters, &total);
            else {
                uint16_t available = 0, all = 0;
                (void)xxemul_host_dos_drive_space(t->root[drive], &available, &all);
                bytes = 4096;
                clusters = available > 0x7fff ? 0x7fff : available;
                total = all > 0x7fff ? 0x7fff : all;
            }
            poke(at, l1, 4, clusters);
            poke(at, l1 + 4, 4, total);
            poke(at, l1 + 8, 4, 512);
            poke(at, l1 + 12, 4, bytes / 512);
            *d0 = 0;
            return 1;
        }
        case 0x39: case 0x3a: case 0x41:
            if (!tos_guest_string(at, l1, name, sizeof(name))) {
                *d0 = (uint32_t)E_PTHNF;
                return 1;
            }
            *d0 = (uint32_t)change_entry(at, function, name, NULL);
            return 1;
        case 0x56:
            if (!tos_guest_string(at, peek(at, args + 4, 4), name, sizeof(name)) || !tos_guest_string(at, peek(at, args + 8, 4), other, sizeof(other))) {
                *d0 = (uint32_t)E_PTHNF;
                return 1;
            }
            *d0 = (uint32_t)change_entry(at, function, name, other);
            return 1;
        case 0x3b: {
            unsigned drive;
            tos_entry *entries;
            if (!tos_guest_string(at, l1, name, sizeof(name)) || !tos_split_path(at, name, &drive, other)) *d0 = (uint32_t)E_PTHNF;
            else if (!drive_exists(at, drive)) *d0 = (uint32_t)E_DRIVE;
            else {
                result = tos_list(at, drive, other, "*.*", 0, &entries);
                free(entries);
                if (result >= 0) strcpy(p->directory[drive], other);
                *d0 = result < 0 ? (uint32_t)E_PTHNF : 0;
            }
            return 1;
        }
        case 0x47: {
            unsigned drive = peek(at, args + 6, 2) ? peek(at, args + 6, 2) - 1u : p->drive;
            if (!drive_exists(at, drive)) *d0 = (uint32_t)E_DRIVE;
            else {
                for (unsigned i = 0; i <= strlen(p->directory[drive]); ++i) poke(at, l1 + i, 1, (uint8_t)p->directory[drive][i]);
                *d0 = 0;
            }
            return 1;
        }
        case 0x3c: case 0x3d:
            if (!tos_guest_string(at, l1, name, sizeof(name))) {
                *d0 = (uint32_t)E_PTHNF;
                return 1;
            }
            result = open_file(at, name, (int)peek(at, args + 6, 2) & 3, function == 0x3c);
            *d0 = (uint32_t)(result >= 0 ? result + 6 : result);
            return 1;
        case 0x3e:
            target = handle_target(at, (int16_t)w1);
            if (target == E_IHNDL) *d0 = (uint32_t)E_IHNDL;
            else {
                if ((int16_t)w1 >= 6) close_handle(at, (int)w1 - 6);
                else if ((int16_t)w1 >= 0 && target >= 0) {
                    release_file(at, target);
                    p->standard[w1] = w1 < 2 ? DEVICE_CON : w1 == 2 ? DEVICE_AUX : w1 == 3 ? DEVICE_PRN : DEVICE_CON;
                }
                *d0 = 0;
            }
            return 1;
        case 0x3f: {
            uint32_t count = peek(at, args + 4, 4), buffer = peek(at, args + 8, 4), room;
            uint8_t *memory;
            target = handle_target(at, (int16_t)w1);
            if (target == E_IHNDL) {
                *d0 = (uint32_t)E_IHNDL;
                return 1;
            }
            if (target == DEVICE_CON) {
                uint32_t size;
                if (!count) {
                    *d0 = 0;
                    return 1;
                }
                if (count == 1) {
                    if (!tos_key_wait(at, &key)) return 2;
                    tos_console_byte(at, (uint8_t)key);
                    poke(at, buffer, 1, key);
                    *d0 = 1;
                    return 1;
                }
                result = edit_line(at, count > 255 ? 255 : (int)count);
                if (result != 1) return result == 2 ? 2 : 1;
                size = (uint32_t)t->line_size;
                for (uint32_t i = 0; i < size; ++i) poke(at, buffer + i, 1, t->line[i]);
                tos_console_byte(at, 13);
                *d0 = size;
                return 1;
            }
            if (target < 0) {
                *d0 = 0;
                return 1;
            }
            buffer &= 0xffffffu;
            room = buffer < at->h.ram_size ? at->h.ram_size - buffer : 0;
            if (count > room) count = room;
            memory = atari_memory(at, buffer, count, 1);
            *d0 = memory && count ? file_result(xx_io_read(t->file[target].io, memory, count)) : 0;
            if ((int32_t)*d0 < 0) *d0 = (uint32_t)E_ACCDN;
            return 1;
        }
        case 0x40: {
            uint32_t count = peek(at, args + 4, 4), buffer = peek(at, args + 8, 4);
            const uint8_t *memory = atari_memory(at, buffer, count, 0);
            target = handle_target(at, (int16_t)w1);
            if (target == E_IHNDL) *d0 = (uint32_t)E_IHNDL;
            else if (!memory) *d0 = (uint32_t)E_IMBA;
            else if (target < 0) {
                for (uint32_t i = 0; i < count; ++i) output_device(at, target, memory[i]);
                *d0 = count;
            } else if (!t->file[target].mode) *d0 = (uint32_t)E_ACCDN;
            else {
                ssize_t written = count ? xx_io_write(t->file[target].io, memory, count) : 0;
                t->file[target].written = 1;
                *d0 = written < 0 ? (uint32_t)E_ACCDN : (uint32_t)written;
            }
            return 1;
        }
        case 0x42: {
            int32_t offset = (int32_t)l1;
            int64_t base, size;
            unsigned mode = peek(at, args + 8, 2);
            target = handle_target(at, (int16_t)peek(at, args + 6, 2));
            if (target < 0) {
                *d0 = target == E_IHNDL ? (uint32_t)E_IHNDL : 0;
                return 1;
            }
            size = xx_io_size(t->file[target].io);
            base = mode == 1 ? xx_io_tell(t->file[target].io) : mode == 2 ? size : 0;
            if (mode > 2) *d0 = (uint32_t)E_CTRL;
            else if (base + offset < 0 || base + offset > size) *d0 = (uint32_t)E_RANGE;
            else {
                (void)xx_io_seek64(t->file[target].io, base + offset, SEEK_SET);
                *d0 = (uint32_t)(base + offset);
            }
            return 1;
        }
        case 0x43:
            if (!tos_guest_string(at, l1, name, sizeof(name))) {
                *d0 = (uint32_t)E_PTHNF;
                return 1;
            }
            *d0 = (uint32_t)file_attributes(at, name, (int)peek(at, args + 6, 2) & 1, (uint16_t)peek(at, args + 8, 2));
            return 1;
        case 0x45:
            target = w1 < 6 ? p->standard[w1] : E_IHNDL;
            if (target == E_IHNDL) {
                *d0 = (uint32_t)E_IHNDL;
                return 1;
            }
            if (target >= 0) {
                int slot = 0;
                while (slot < TOS_FILES && t->file[slot].references) ++slot;
                if (slot == TOS_FILES) {
                    *d0 = (uint32_t)E_NHNDL;
                    return 1;
                }
                ++t->file[target].references;
                memset(&t->file[slot], 0, sizeof(t->file[slot]));
                t->file[slot].references = t->file[slot].opened = 1;
                t->file[slot].owner = (int8_t)t->current;
                t->file[slot].duplicate = (int8_t)(target + 1);
                *d0 = (uint32_t)slot + 6;
            } else *d0 = (uint32_t)(int32_t)target & 0xffffu;
            return 1;
        case 0x46:
            target = handle_target(at, (int16_t)peek(at, args + 4, 2));
            if (w1 > 5 || target == E_IHNDL) *d0 = (uint32_t)E_IHNDL;
            else {
                if (target >= 0) ++t->file[target].references;
                release_file(at, p->standard[w1]);
                p->standard[w1] = (int16_t)target;
                *d0 = 0;
            }
            return 1;
        case 0x44:
            *d0 = l1 == 0xffffffffu ? largest_block(t) : tos_allocate(at, l1);
            return 1;
        case 0x48: *d0 = l1 == 0xffffffffu ? largest_block(t) : tos_allocate(at, l1); return 1;
        case 0x49: *d0 = (uint32_t)tos_free(at, l1); return 1;
        case 0x4a: *d0 = (uint32_t)shrink(at, peek(at, args + 4, 4), peek(at, args + 8, 4)); return 1;
        case 0x4b: {
            uint32_t path = peek(at, args + 4, 4), tail = peek(at, args + 8, 4), environment = peek(at, args + 12, 4), pc = at->e->m68k.pc;
            int32_t status;
            if (w1 == 4 || w1 == 6) status = launch(at, tail, w1 == 6);
            else if (w1 == 5) status = create_basepage(at, 0, tail, environment);
            else {
                status = tos_guest_string(at, path, name, sizeof(name)) ? tos_execute(at, (int)w1, name, tail, environment) : E_PTHNF;
            }
            if (at->e->m68k.pc == pc) *d0 = (uint32_t)status;
            return 1;
        }
        case 0x4e:
            if (!tos_guest_string(at, l1, name, sizeof(name))) {
                *d0 = (uint32_t)E_PTHNF;
                return 1;
            }
            *d0 = (uint32_t)search_first(at, name, peek(at, args + 6, 2));
            return 1;
        case 0x4f: *d0 = (uint32_t)search_next(at); return 1;
        case 0x57: {
#if !defined(_WIN32)
            struct stat info;
#endif
            uint16_t date = 0, time_of_day = 0;
            target = handle_target(at, (int16_t)peek(at, args + 6, 2));
            if (target < 0) {
                *d0 = (uint32_t)E_IHNDL;
                return 1;
            }
            if (!peek(at, args + 8, 2)) {
#if defined(_WIN32)
                uint64_t nanoseconds;
                if (t->file[target].path[0] && xxemul_host_file_modified(t->file[target].path, &nanoseconds, 0))
                    host_time((time_t)(nanoseconds / UINT64_C(1000000000)), &date, &time_of_day);
#else
                if (t->file[target].path[0] && stat(t->file[target].path, &info) == 0) host_time(info.st_mtime, &date, &time_of_day);
#endif
                poke(at, l1, 2, time_of_day);
                poke(at, l1 + 2, 2, date);
            }
            *d0 = 0;
            return 1;
        }
        default: *d0 = (uint32_t)E_CTRL; return 1;
    }
}

/* --- BIOS and XBIOS ------------------------------------------------------------------------------------ */

static int32_t transfer_sectors(xxemul_atari *at, uint32_t buffer, unsigned drive, unsigned track, unsigned side, unsigned sector, unsigned count, int writing)
{
    while (count--) {
        uint8_t *data, *memory = atari_memory(at, buffer, 512, !writing);
        if (drive > 1 || !at->disk[drive].data) return -2; /* EDRVNR */
        if (!memory || !atari_disk_sector(&at->disk[drive], track, side, sector, &data)) return -8; /* ESECNF */
        if (writing) {
            if (!at->disk[drive].writable) return -13;
            memcpy(data, memory, 512);
            at->disk[drive].dirty = 1;
        } else memcpy(memory, data, 512);
        buffer += 512;
        ++sector;
    }
    return 0;
}

static uint32_t bios_parameters(xxemul_atari *at, unsigned drive)
{
    uint8_t *out = at->e->region_data + TOS_BPB;
    const uint8_t *b;
    uint32_t sector, cluster, reserved, fats, root, total, fat_size, data;
    if (drive > 1 || !at->disk[drive].data) return 0;
    b = at->disk[drive].data;
    sector = b[11] | (b[12] << 8);
    cluster = b[13];
    reserved = 1; /* TOS does not read these two */
    fats = 2;
    root = b[17] | (b[18] << 8);
    total = b[19] | (b[20] << 8);
    fat_size = b[22] | (b[23] << 8);
    if (!sector || !cluster) return 0;
    root = (root * 32 + sector - 1) / sector;
    data = reserved + fats * fat_size + root;
    put16(out, sector);
    put16(out + 2, cluster);
    put16(out + 4, sector * cluster);
    put16(out + 6, root);
    put16(out + 8, fat_size);
    put16(out + 10, reserved + fat_size);
    put16(out + 12, data);
    put16(out + 14, total > data ? (total - data) / cluster : 0);
    put16(out + 16, 0);
    return TOS_BPB;
}

static int bios(xxemul_atari *at)
{
    uint32_t args = tos_arguments(at), *d0 = &reg_d(at)[0], w1 = peek(at, args + 2, 2), key;
    switch (peek(at, args, 2)) {
        case 0: { /* Getmpb */
            uint32_t mpb = peek(at, args + 2, 4);
            poke(at, mpb, 4, 0x48e);
            poke(at, mpb + 4, 4, 0);
            poke(at, mpb + 8, 4, 0x48e);
            poke(at, 0x48e, 4, 0);
            poke(at, 0x492, 4, peek(at, 0x432, 4));
            poke(at, 0x496, 4, peek(at, 0x436, 4) - peek(at, 0x432, 4));
            poke(at, 0x49a, 4, 0);
            return 1;
        }
        case 1: *d0 = w1 == 2 && tos_key_ready(at) ? 0xffffffffu : 0; return 1;
        case 2:
            if (w1 != 2) {
                *d0 = 0;
                return 1;
            }
            if (!tos_key_wait(at, &key)) return 2;
            *d0 = key;
            return 1;
        case 3: {
            uint8_t c = (uint8_t)peek(at, args + 4, 2);
            if (w1 == 2) tos_console_byte(at, c);
            else if (w1 == 4) atari_ikbd_write(at, c);
            else if (w1 == 5) {
                cursor_draw(at, 0);
                raw_character(at, c);
                xxemul_emit_output(at->e, 1, &c, 1);
            }
            return 1;
        }
        case 4: { /* Rwabs */
            uint32_t mode = w1, buffer = peek(at, args + 4, 4), count = peek(at, args + 8, 2), sector = peek(at, args + 10, 2), drive = peek(at, args + 12, 2);
            const atari_disk *disk = drive < 2 ? &at->disk[drive] : NULL;
            *d0 = 0;
            if (!disk || !disk->data) {
                *d0 = (uint32_t)-2;
                return 1;
            }
            for (; count && !*d0; --count, ++sector, buffer += 512)
                *d0 = (uint32_t)transfer_sectors(at, buffer, drive, sector / disk->sectors / disk->sides, sector / disk->sectors % disk->sides, sector % disk->sectors + 1, 1, (int)mode & 1);
            if (mode & 1) close_volume(at, drive);
            return 1;
        }
        case 5: { /* Setexc */
            uint32_t vector = peek(at, args + 4, 4), address = w1 * 4u;
            *d0 = peek(at, address, 4);
            if (vector != 0xffffffffu) poke(at, address, 4, vector);
            return 1;
        }
        case 6: *d0 = 20; return 1;
        case 7: *d0 = bios_parameters(at, w1); return 1;
        case 8: *d0 = 0xffffffffu; return 1;
        case 9:
            *d0 = w1 < 2 && at->disk[w1].changed > at->h.clock ? 2 : 0;
            at->e->m68k.a[0] = TOS_GEM + 0x1f0; /* a ROM leaves a pointer to its own data here, and Omikron BASIC writes through it */
            return 1;
        case 10: tos_drive_exists(at, d0); return 1;
        case 11:
            *d0 = at->tos->shift;
            if (w1 != 0xffff) at->tos->shift = (uint8_t)w1;
            return 1;
        default: return 1;
    }
}

static void mfp_enable(xxemul_atari *at, unsigned channel, int enabled)
{
    static const uint8_t enable[2] = {0x09, 0x07}, mask[2] = {0x15, 0x13};
    unsigned high = channel > 7;
    uint32_t bit = 1u << (channel & 7), value;
    uint16_t sr = at->e->m68k.sr;
    at->e->m68k.sr |= 0x2000;
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t address = 0xfffa00u + (i ? mask[high] : enable[high]);
        (void)xxemul_atari_read(at->e, address, 1, &value);
        (void)xxemul_atari_write(at->e, address, 1, enabled ? value | bit : value & ~bit);
    }
    at->e->m68k.sr = sr;
}

static void mfp_put(xxemul_atari *at, unsigned reg, uint32_t value)
{
    uint16_t sr = at->e->m68k.sr;
    at->e->m68k.sr |= 0x2000;
    (void)xxemul_atari_write(at->e, 0xfffa01u + reg * 2u, 1, value);
    at->e->m68k.sr = sr;
}

static int xbios(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    uint32_t args = tos_arguments(at), *d0 = &reg_d(at)[0], w1 = peek(at, args + 2, 2), l1 = peek(at, args + 2, 4);
    unsigned function = peek(at, args, 2);
    switch (function) {
        case 0: { /* Initmous */
            uint32_t parameters = peek(at, args + 4, 4), vector = peek(at, args + 8, 4);
            if (w1 == 0) {
                atari_ikbd_write(at, 0x12);
                poke(at, TOS_KBDV + 16, 4, (uint32_t)stub_address(CALL_MOUSE));
            } else {
                atari_ikbd_write(at, peek(at, parameters, 1) ? 0x0f : 0x10);
                atari_ikbd_write(at, 0x07);
                atari_ikbd_write(at, (uint8_t)peek(at, parameters + 1, 1));
                if (w1 == 1) {
                    atari_ikbd_write(at, 0x0b);
                    atari_ikbd_write(at, (uint8_t)peek(at, parameters + 2, 1));
                    atari_ikbd_write(at, (uint8_t)peek(at, parameters + 3, 1));
                    atari_ikbd_write(at, 0x08);
                } else if (w1 == 2) {
                    atari_ikbd_write(at, 0x09);
                    for (unsigned i = 0; i < 4; ++i) atari_ikbd_write(at, (uint8_t)peek(at, parameters + 4 + i, 1));
                    atari_ikbd_write(at, 0x0c);
                    atari_ikbd_write(at, (uint8_t)peek(at, parameters + 2, 1));
                    atari_ikbd_write(at, (uint8_t)peek(at, parameters + 3, 1));
                    atari_ikbd_write(at, 0x0e);
                    atari_ikbd_write(at, 0);
                    for (unsigned i = 0; i < 4; ++i) atari_ikbd_write(at, (uint8_t)peek(at, parameters + 8 + i, 1));
                } else {
                    atari_ikbd_write(at, 0x0a);
                    atari_ikbd_write(at, (uint8_t)peek(at, parameters + 2, 1));
                    atari_ikbd_write(at, (uint8_t)peek(at, parameters + 3, 1));
                }
                poke(at, TOS_KBDV + 16, 4, vector);
            }
            *d0 = 0xffffffffu;
            return 1;
        }
        case 2: *d0 = at->h.video_base; return 1;
        case 3: *d0 = tos_screen(at); return 1;
        case 4: *d0 = (uint32_t)t->rez; return 1;
        case 5: {
            uint32_t physical = peek(at, args + 6, 4);
            int16_t rez = (int16_t)peek(at, args + 10, 2);
            cursor_draw(at, 0);
            if (l1 != 0xffffffffu) poke(at, 0x44e, 4, l1);
            if (physical != 0xffffffffu) at->h.video_base = physical & 0xffff00;
            if (rez >= 0 && rez < 3) tos_set_resolution(at, rez);
            return 1;
        }
        case 6: poke(at, 0x45a, 4, l1); return 1;
        case 7: {
            int16_t color = (int16_t)peek(at, args + 4, 2);
            *d0 = at->h.palette[w1 & 15];
            if (color >= 0) at->h.palette[w1 & 15] = (uint16_t)(color & 0x777);
            return 1;
        }
        case 8: case 9: case 19: { /* Floprd, Flopwr, Flopver */
            uint32_t drive = peek(at, args + 10, 2), sector = peek(at, args + 12, 2), track = peek(at, args + 14, 2), side = peek(at, args + 16, 2), count = peek(at, args + 18, 2);
            if (function == 19) *d0 = 0;
            else *d0 = (uint32_t)transfer_sectors(at, l1, drive, track, side, sector, count, function == 9);
            if (function == 9 && drive < 2) close_volume(at, drive);
            return 1;
        }
        case 10: *d0 = 0xffffffffu; return 1;
        case 12:
            return 1;
        case 13: {
            uint32_t vector = peek(at, args + 4, 4);
            mfp_enable(at, w1 & 15, 0);
            poke(at, 0x100 + (w1 & 15) * 4, 4, vector);
            mfp_enable(at, w1 & 15, 1);
            return 1;
        }
        case 14: *d0 = TOS_IOREC + (w1 % 3) * 14; return 1;
        case 15: *d0 = 0; return 1;
        case 16:
            for (unsigned i = 0; i < 3; ++i) {
                uint32_t table = peek(at, args + 2 + i * 4, 4);
                if (table != 0xffffffffu) poke(at, TOS_KEYTBL + i * 4, 4, table);
            }
            *d0 = TOS_KEYTBL;
            return 1;
        case 17:
            t->random = t->random * 3141592621u + 1;
            *d0 = t->random >> 8;
            return 1;
        case 20: return 1;
        case 21:
            switch (w1) {
                case 0: t->cursor_shown = 0; break;
                case 1: t->cursor_shown = 1; break;
                case 2: t->cursor_flags |= 1; break;
                case 3: t->cursor_flags &= ~1; break;
                case 4: t->blink_rate = (int)peek(at, args + 4, 2); break;
                case 5: *d0 = (uint32_t)t->blink_rate; break;
                default: break;
            }
            return 1;
        case 22: (void)set_clock(at, (int)peek(at, args + 4, 2), (int)peek(at, args + 6, 2)); return 1;
        case 23: {
            uint16_t date, time_of_day;
            host_time(guest_now(at), &date, &time_of_day);
            *d0 = ((uint32_t)date << 16) | time_of_day;
            return 1;
        }
        case 24: for (unsigned i = 0; i < 3; ++i) poke(at, TOS_KEYTBL + i * 4, 4, TOS_KEYS + i * 128); return 1;
        case 25: {
            uint32_t buffer = peek(at, args + 4, 4);
            for (unsigned i = 0; i <= w1; ++i) atari_ikbd_write(at, (uint8_t)peek(at, buffer + i, 1));
            return 1;
        }
        case 26: mfp_enable(at, w1 & 15, 0); return 1;
        case 27: mfp_enable(at, w1 & 15, 1); return 1;
        case 28: {
            uint32_t reg = peek(at, args + 4, 2);
            if (reg & 0x80) atari_ym_write(at, reg & 15, (uint8_t)w1);
            *d0 = at->h.ym.reg[reg & 15];
            return 1;
        }
        case 29: atari_ym_write(at, 14, (uint8_t)(at->h.ym.reg[14] & w1)); return 1;
        case 30: atari_ym_write(at, 14, (uint8_t)(at->h.ym.reg[14] | w1)); return 1;
        case 31: { /* Xbtimer */
            static const uint8_t channels[4] = {MFP_TIMER_A, MFP_TIMER_B, MFP_TIMER_C, MFP_TIMER_D};
            uint32_t control = peek(at, args + 4, 2), data = peek(at, args + 6, 2), vector = peek(at, args + 8, 4);
            if (w1 > 3) return 1;
            mfp_enable(at, channels[w1], 0);
            if (w1 < 2) {
                mfp_put(at, 12 + w1, 0);
                mfp_put(at, 15 + w1, data);
                mfp_put(at, 12 + w1, control);
            } else {
                uint8_t c = at->h.timer[2].control, d = at->h.timer[3].control;
                mfp_put(at, 14, w1 == 2 ? d : (uint32_t)c << 4);
                mfp_put(at, 15 + w1, data);
                if (w1 == 2) c = (uint8_t)((control > 7 ? control >> 4 : control) & 7);
                else d = control & 7;
                mfp_put(at, 14, ((uint32_t)c << 4) | d);
            }
            if (vector != 0xffffffffu) {
                poke(at, 0x100 + channels[w1] * 4u, 4, vector);
                mfp_enable(at, channels[w1], 1);
            }
            return 1;
        }
        case 32:
            *d0 = t->sound;
            if (l1 != 0xffffffffu) {
                t->sound = l1;
                t->sound_delay = 0;
            }
            return 1;
        case 33: *d0 = 0; return 1;
        case 34: *d0 = TOS_KBDV; return 1;
        case 35:
            *d0 = (t->repeat_delay << 8) | t->repeat_rate;
            if ((int16_t)w1 > 0) t->repeat_delay = w1 & 0xff;
            if ((int16_t)peek(at, args + 4, 2) > 0) t->repeat_rate = peek(at, args + 4, 2) & 0xff;
            return 1;
        case 36: return 1;
        case 37:
            if (!t->wait_until) t->wait_until = at->h.frames + 1; /* the next vertical blank */
            if (at->h.frames < t->wait_until) return tos_wait(at, 2);
            t->wait_until = 0;
            return 1;
        case 38: { /* Supexec: the function returns to the stub's RTE */
            uint32_t sp = at->e->m68k.a[7] - 4;
            poke(at, sp, 4, at->e->m68k.pc + 2);
            at->e->m68k.a[7] = at->e->m68k.ssp = sp;
            at->e->m68k.pc = l1;
            return 1;
        }
        case 64: *d0 = 0; return 1; /* no blitter */
        default: *d0 = function; return 1;
    }
}

/* --- start-up ---------------------------------------------------------------------------------------------- */

static uint32_t emit(xxemul_atari *at, uint32_t address, const uint16_t *words, unsigned count)
{
    for (unsigned i = 0; i < count; ++i, address += 2) poke(at, address, 2, words[i]);
    return address;
}
#define EMIT(address, ...) emit(at, address, (const uint16_t[]){__VA_ARGS__}, sizeof((const uint16_t[]){__VA_ARGS__}) / sizeof(uint16_t))

static void make_stubs(xxemul_atari *at)
{
    uint32_t code = TOS_STUBS + 0x300, rts = TOS_STUBS + 0x2f8;
    for (unsigned i = 1; i < 0x50; ++i) EMIT((uint32_t)stub_address(i), (uint16_t)(ATARI_CALL + i), 0x4e73); /* call; rte */
    EMIT(rts, 0x4e75);
    for (unsigned v = 2; v < 0x40; ++v) poke(at, v * 4, 4, (uint32_t)stub_address(CALL_EXCEPTION + (v < 16 ? v : 0)));
    for (unsigned v = 0x40; v < 0x50; ++v) poke(at, v * 4, 4, rts + 2);
    EMIT(rts + 2, 0x4e73);
    poke(at, 33 * 4, 4, (uint32_t)stub_address(CALL_GEMDOS));
    poke(at, 34 * 4, 4, (uint32_t)stub_address(CALL_GEM));
    poke(at, 45 * 4, 4, (uint32_t)stub_address(CALL_BIOS));
    poke(at, 46 * 4, 4, (uint32_t)stub_address(CALL_XBIOS));
    poke(at, 10 * 4, 4, (uint32_t)stub_address(CALL_LINEA));
    poke(at, 4, 4, (uint32_t)stub_address(CALL_REBOOT));
    /* the program ends: jsr etv_term, then the host */
    EMIT((uint32_t)stub_address(CALL_TERMINATE), 0x2078, 0x0408, 0x4e90, ATARI_CALL + CALL_TERMINATE); /* movea.l $408.w,a0; jsr (a0) */
    EMIT((uint32_t)stub_address(CALL_SHELL), ATARI_CALL + CALL_SHELL, 0x60fc);                          /* bra.s * */
    EMIT((uint32_t)stub_address(CALL_MOUSE), ATARI_CALL + CALL_MOUSE, 0x4e75);
    /* horizontal blank: raise the interrupt mask of the interrupted program */
    poke(at, 26 * 4, 4, code);
    code = EMIT(code, 0x0057, 0x0300, 0x4e73);
    /* vertical blank: the host's part, then the functions of the queue at $456 */
    poke(at, 28 * 4, 4, code);
    code = EMIT(code, 0x48e7, 0xfffe, ATARI_CALL + CALL_VBL, 0x4a40, 0x6720,          /* movem; call; tst.w d0; beq.s done */
                0x3e38, 0x0454, 0x671a, 0x5347, 0x2078, 0x0456,                       /* move.w $454,d7; beq; subq #1,d7; movea.l $456,a0 */
                0x2218, 0x670c, 0x2241, 0x48e7, 0x0180, 0x4e91, 0x4cdf, 0x0180,       /* loop: move.l (a0)+,d1; beq next; movea.l d1,a1; push d7/a0; jsr (a1); pop */
                0x51cf, 0xffee, 0x4cdf, 0x7fff, 0x4e73);                              /* next: dbf d7,loop; done: movem; rte */
    /* timer C: $4ba counts at 200 Hz, etv_timer runs at 50 Hz */
    poke(at, 0x45 * 4, 4, code);
    code = EMIT(code, 0x52b8, 0x04ba, 0x48e7, 0xfffe, ATARI_CALL + CALL_TIMER, 0x4a40, 0x670c, 0x3f3c, 0x0014, 0x2078, 0x0400, 0x4e90, 0x548f,
                0x11fc, 0x00df, 0xfa11, 0x4cdf, 0x7fff, 0x4e73);
    /* keyboard and MIDI: midisys and ikbdsys until the interrupt line is quiet */
    poke(at, 0x46 * 4, 4, code);
    code = EMIT(code, 0x48e7, 0xfffe, 0x2078, TOS_KBDV + 28, 0x4e90, 0x2078, TOS_KBDV + 32, 0x4e90, 0x0838, 0x0004, 0xfa01, 0x67ec,
                0x11fc, 0x00bf, 0xfa11, 0x4cdf, 0x7fff, 0x4e73);
    for (unsigned i = 0; i < 7; ++i) poke(at, TOS_KBDV + i * 4, 4, rts);
    poke(at, TOS_KBDV + 16, 4, (uint32_t)stub_address(CALL_MOUSE));
    poke(at, TOS_KBDV + 28, 4, rts);
    poke(at, TOS_KBDV + 32, 4, code); /* ikbdsys: call; tst.w d0; beq; move.l a0,-(sp); jsr (a1); addq #4,sp; rts */
    code = EMIT(code, ATARI_CALL + CALL_IKBD, 0x4a40, 0x6706, 0x2f08, 0x4e91, 0x588f, 0x4e75);
    poke(at, 0x400, 4, rts); /* etv_timer */
    poke(at, 0x404, 4, code);
    code = EMIT(code, 0x70ff, 0x4e75); /* etv_critic: an error */
    poke(at, 0x408, 4, rts); /* etv_term */
}

static void make_fonts(xxemul_atari *at)
{
    uint8_t *ram = at->e->region_data;
    for (unsigned c = 0; c < 256; ++c) {
        for (unsigned y = 0; y < 8; ++y) ram[TOS_FONT8 + y * 256 + c] = xxemul_display_font_row((uint8_t)c, 8, y);
        for (unsigned y = 0; y < 16; ++y) ram[TOS_FONT16 + y * 256 + c] = xxemul_display_font_row((uint8_t)c, 16, y);
        for (unsigned y = 0; y < 6; ++y) { /* six columns and six of the seven rows */
            uint8_t bits = xxemul_display_font_row((uint8_t)c, 8, y < 3 ? y : y + 1);
            unsigned x = c * 6;
            for (unsigned i = 0; i < 6; ++i)
                if (bits & (0x80u >> i)) ram[TOS_FONT6 + y * 192 + ((x + i) >> 3)] |= (uint8_t)(0x80u >> ((x + i) & 7));
        }
    }
    for (unsigned c = 0; c <= 256; ++c) {
        put16(ram + TOS_OFFSETS + c * 2, c * 8);
        put16(ram + TOS_OFFSETS6 + c * 2, c * 6);
    }
    for (unsigned i = 0; i < 3; ++i) {
        static const uint16_t point[3] = {8, 9, 10}, top[3] = {4, 6, 13}, height[3] = {6, 8, 16}, width[3] = {6, 8, 8}, form[3] = {192, 256, 256};
        static const uint16_t descent[3] = {1, 1, 2}, ascent[3] = {4, 6, 11}, half[3] = {3, 4, 8};
        static const uint32_t data[3] = {TOS_FONT6, TOS_FONT8, TOS_FONT16};
        uint8_t *h = ram + TOS_FONTS + i * 88;
        put16(h, 1);
        put16(h + 2, point[i]);
        memcpy(h + 4, i == 0 ? "6x6 system font" : i == 1 ? "8x8 system font" : "8x16 system font", 16);
        put16(h + 36, 0);
        put16(h + 38, 255);
        put16(h + 40, top[i]);
        put16(h + 42, ascent[i]);
        put16(h + 44, half[i]);
        put16(h + 46, descent[i]);
        put16(h + 48, height[i] - 1u - top[i]);
        put16(h + 50, width[i]);
        put16(h + 52, width[i]);
        put16(h + 58, 1);
        put16(h + 60, 1);
        put16(h + 62, 0x5555);
        put16(h + 64, 0x5555);
        put16(h + 66, 0x000c);
        put32(h + 72, i ? TOS_OFFSETS : TOS_OFFSETS6);
        put32(h + 76, data[i]);
        put16(h + 80, form[i]);
        put16(h + 82, height[i]);
        put32(h + 84, i < 2 ? TOS_FONTS + (i + 1) * 88u : 0);
    }
}

int atari_tos_create(xxemul_atari *at)
{
    static const uint16_t tos_date[] = {0x0106, 0x1989};
    uint8_t *ram = at->e->region_data;
    uint32_t screen = at->h.ram_size - 0x8000;
    atari_tos *t = calloc(1, sizeof(*t));
    if (!t) return 0;
    at->tos = t;
    memset(ram, 0, TOS_MEMBOT);
    make_stubs(at);
    make_fonts(at);
    keys_initialize(ram + TOS_KEYS);
    for (unsigned i = 0; i < 3; ++i) put32(ram + TOS_KEYTBL + i * 4, TOS_KEYS + i * 128);
    put32(ram + 0x420, 0x752019f3);
    put32(ram + 0x43a, 0x237698aa);
    put32(ram + 0x51a, 0x5555aaaa);
    ram[0x424] = 0x0a;
    put32(ram + 0x42e, at->h.ram_size);
    put32(ram + 0x432, TOS_MEMBOT);
    put32(ram + 0x436, screen);
    put16(ram + 0x440, 3);
    put16(ram + 0x442, 20);
    put16(ram + 0x444, 1);
    put32(ram + 0x44e, screen);
    put16(ram + 0x452, 1);
    put16(ram + 0x454, 8);
    put32(ram + 0x456, TOS_VBL_LIST);
    ram[0x484] = 7;
    put16(ram + 0x4ee, 0xffff); /* _dumpflg: no screen dump is wanted */
    put32(ram + 0x4f2, TOS_HEADER);
    put32(ram + 0x4fa, TOS_MEMBOT);
    put32(ram + 0x4c6, TOS_GEM + 0x8000);
    put16(ram + TOS_HEADER, 0x601e);
    put16(ram + TOS_HEADER + 2, 0x0104);
    put32(ram + TOS_HEADER + 4, (uint32_t)stub_address(CALL_REBOOT));
    put32(ram + TOS_HEADER + 8, TOS_HEADER);
    put32(ram + TOS_HEADER + 12, TOS_MEMBOT);
    put32(ram + TOS_HEADER + 16, (uint32_t)stub_address(CALL_REBOOT));
    put16(ram + TOS_HEADER + 24, tos_date[0]);
    put16(ram + TOS_HEADER + 26, tos_date[1]);
    put16(ram + TOS_HEADER + 28, 0x0006);
    put16(ram + TOS_HEADER + 30, 0x1226);
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t *rec = ram + TOS_IOREC + i * 14;
        put32(rec, i == 1 ? TOS_KEY_BUFFER : TOS_KEY_BUFFER + 0x110);
        put16(rec + 4, i == 1 ? 256 : 16);
        put16(rec + 10, i == 1 ? 64 : 4);
        put16(rec + 12, i == 1 ? 192 : 12);
    }
    /* the process that starts the others */
    put32(ram + TOS_SHELL, TOS_SHELL);
    put32(ram + TOS_SHELL + 4, screen);
    put32(ram + TOS_SHELL + 32, TOS_SHELL + 128);
    put32(ram + TOS_SHELL + 44, TOS_ENVIRONMENT);
    memcpy(ram + TOS_ENVIRONMENT, "PATH=\0C:\\\0\0", 12);
    t->process[0].used = 1;
    t->process[0].basepage = TOS_SHELL;
    t->process[0].dta = TOS_SHELL + 128;
    t->process[0].standard[0] = t->process[0].standard[1] = DEVICE_CON;
    t->process[0].standard[2] = DEVICE_AUX;
    t->process[0].standard[3] = DEVICE_PRN;
    t->process[0].standard[4] = t->process[0].standard[5] = DEVICE_CON;
    t->process[0].drive = at->kind == XXEMUL_ATARI_DISK ? 0 : 2;
    t->block[0].address = TOS_MEMBOT;
    t->block[0].size = screen - TOS_MEMBOT;
    t->block[0].owner = -1;
    t->block_count = 1;
    t->repeat_delay = 25;
    t->repeat_rate = 5;
    t->blink_rate = 20;
    t->cursor_flags = 1;
    t->random = 1;
    at->h.video_base = at->h.video_counter = screen;
    at->h.memctrl = 0x0a;
    if (!atari_gem_create(at)) return 0;
    tos_set_resolution(at, at->h.mono ? 2 : 0);
    /* timer C at 200 Hz, keyboard interrupts */
    at->h.vr = 0x48;
    at->h.ier = at->h.imr = (1u << MFP_TIMER_C) | (1u << MFP_ACIA);
    mfp_put(at, 17, 192);
    mfp_put(at, 14, 0x50);
    at->h.kbd_control = 0x96;
    atari_ikbd_write(at, 0x08);
    at->h.joystick_mode = 1;
    at->e->m68k.sr = 0x2300;
    at->e->m68k.a[7] = at->e->m68k.ssp = TOS_STACK;
    at->e->m68k.usp = TOS_STACK - 0x800;
    at->e->m68k.pc = (uint32_t)stub_address(CALL_SHELL);
    return 1;
}

int atari_tos_start(xxemul_atari *at, const char *program, const char *workdir, int argc, const char *const *argv)
{
    atari_tos *t = at->tos;
    size_t used = 0;
    if (workdir && !t->root[2] && !atari_tos_mount(at, 2, workdir)) return 0;
    for (int i = 1; i < argc; ++i) {
        size_t length;
        if (!argv[i]) return 0;
        length = strlen(argv[i]);
        if (used + length + 2 > 125) return 0;
        if (used) t->tail[used++] = ' ';
        memcpy(t->tail + used, argv[i], length + 1);
        used += length;
    }
    if (at->kind == XXEMUL_ATARI_PROGRAM) {
        const char *base = program, *p;
        uint8_t fields[11];
        char name[14], *out = name;
#if defined(_WIN32)
        char guest_base[260];
#endif
        for (p = program; *p; ++p)
            if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
#if defined(_WIN32)
        if (!xxemul_host_dos_filename(guest_base, sizeof(guest_base), base)) guest_base[0] = 0;
        base = guest_base;
#endif
        if (!xxemul_host_dos_short_pattern(base, fields, 0)) memcpy(fields, "PROGRAM PRG", 11);
        for (unsigned i = 0; i < 8 && fields[i] != ' '; ++i) *out++ = (char)fields[i];
        if (fields[8] != ' ') *out++ = '.';
        for (unsigned i = 8; i < 11 && fields[i] != ' '; ++i) *out++ = (char)fields[i];
        *out = 0;
        snprintf(t->name, sizeof(t->name), "C:\\%s", name);
        if (!memcmp(fields + 8, "TOS", 3) || !memcmp(fields + 8, "TTP", 3)) { /* text programs: 80 columns */
            t->cursor_shown = 1;
            if (!at->h.mono) tos_set_resolution(at, 1);
        }
        t->console = 1;
    }
    return 1;
}

int atari_tos_console(const xxemul_atari *at) { return at->tos->console ? 2 : 0; }

int atari_tos_call(xxemul_atari *at, uint16_t opcode)
{
    unsigned call = opcode & 0xffu;
    uint32_t pc = at->e->m68k.pc & 0xffffffu;
    if (pc < TOS_STUBS || pc >= TOS_IOREC) return 0; /* the guest's own line F */
    switch (call) {
        case CALL_GEMDOS: return gemdos(at);
        case CALL_BIOS: return bios(at);
        case CALL_XBIOS: return xbios(at);
        case CALL_GEM: return atari_gem_call(at);
        case CALL_GEM_RETURN: return atari_gem_return(at);
        case CALL_LINEA: return atari_linea_call(at);
        case CALL_TERMINATE: leave_process(at, 0); return 1;
        case CALL_SHELL: return shell(at);
        case CALL_REBOOT: at->exit_code = 0; return 1;
        case CALL_VBL: return vbl_interrupt(at);
        case CALL_TIMER: return timer_interrupt(at);
        case CALL_IKBD: return ikbd_interrupt(at);
        case CALL_MOUSE: tos_mouse_packet(at, at->e->m68k.a[0]); return 1;
        default: break;
    }
    if (call >= CALL_EXCEPTION) {
        static const char *const names[] = {"an unexpected interrupt", "", "a bus error", "an address error", "an illegal instruction", "a division by zero", "a CHK exception", "a TRAPV exception",
                                            "a privilege violation", "a trace exception", "a line A opcode", "a line F opcode"};
        unsigned vector = call - CALL_EXCEPTION;
        uint32_t sp = at->e->m68k.a[7];
        char message[160];
        if (vector == 2 || vector == 3)
            snprintf(message, sizeof(message), "Atari ST: %s at %06X, address %08X", names[vector], (unsigned)peek(at, sp + 10, 4), (unsigned)peek(at, sp + 2, 4));
        else snprintf(message, sizeof(message), "Atari ST: %s at %06X", vector < 12 ? names[vector] : "an exception", (unsigned)peek(at, sp + 2, 4));
        atari_fail(at, vector == 4 || vector >= 10 ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_ADDRESS_FAULT, message);
        return 1;
    }
    return 0;
}

void atari_tos_destroy(xxemul_atari *at)
{
    atari_tos *t = at->tos;
    if (!t) return;
    atari_gem_destroy(at);
    for (unsigned i = 0; i < TOS_FILES; ++i)
        if (t->file[i].io) {
            if (t->file[i].drive >= 0 && t->file[i].drive < 2 && t->file[i].written) at->disk[t->file[i].drive].dirty = 1;
            xx_io_close(t->file[i].io);
        }
    for (unsigned i = 0; i < 2; ++i)
        if (t->fat[i]) xxemul_fat_close(t->fat[i]);
    for (unsigned i = 0; i < 16; ++i) free(t->root[i]);
    for (unsigned i = 0; i < TOS_SEARCHES; ++i) free(t->search[i].entries);
    free(t);
    at->tos = NULL;
}
