/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* Atari ST images: GEMDOS programs, floppy disks and TOS ROMs. */
#include "xxemul_atarist_machine.h"

static int relocate(uint8_t *text, uint32_t base, uint32_t length, const uint8_t *p, size_t remaining)
{
    uint32_t offset;
    if (remaining < 4) return 0;
    offset = get32(p);
    if (!offset) return 1;
    p += 4;
    remaining -= 4;
    for (;;) {
        if ((offset & 1) || offset > length || length - offset < 4) return 0;
        if (text) put32(text + offset, get32(text + offset) + base);
        /* A delta of 1 contributes 254 bytes, but does not patch a word.
         * Check the total distance, since 1,2 denotes a valid 256-byte gap. */
        const uint32_t previous = offset;
        if (!remaining || !*p) return 1; /* some linkers leave out the final 0 */
        while (remaining && *p == 1) {
            if (length - offset < 254) return 0;
            offset += 254;
            ++p;
            --remaining;
        }
        if (!remaining || !*p || *p > length - offset) return 0;
        offset += *p++;
        --remaining;
        if (offset - previous < 4) return 0;
    }
}

int xxemul_atari_relocations_valid(uint32_t length, const void *stream, size_t size)
{
    return stream && relocate(NULL, 0, length, (const uint8_t *)stream, size);
}

/* DRI uses 14-byte records. GST can store another 14 bytes of the name
 * in the following slot. Symbols are optional and never affect relocation.
 * DATA/BSS offsets may be relative to TEXT or to their own section.
 * Prefer TEXT when no unambiguous section-relative value is present. */
static void atari_labels(xxemul *e, uint32_t base, const uint8_t *table, size_t size, uint32_t text, uint32_t data, uint32_t bss)
{
    enum { SLOT = 14, LONG_NAME = 0x0048 };
    if (!size || size % SLOT) return;
    int relative = 0, text_based = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (size_t pos = 0; pos < size;) {
            const uint8_t *record = table + pos;
            uint16_t flags = get16(record + 8);
            uint32_t value = get32(record + 10);
            pos += (flags & LONG_NAME) ? 2 * SLOT : SLOT;
            if (pos > size) return; /* No partial index for an incomplete extension. */
            if (!record[0]) continue;
            uint32_t start, length;
            const char *scope;
            switch (flags & 0x0f00u) {
                case 0x0200: start = 0; length = text; scope = "TEXT"; break;
                case 0x0400: start = text; length = data; scope = "DATA"; break;
                case 0x0100: start = text + data; length = bss; scope = "BSS"; break;
                default: continue;
            }
            int from_text = value >= start && value - start < length;
            int from_section = value < length;
            if (!pass) {
                if (from_section && !from_text) relative = 1;
                if (from_text && !from_section) text_based = 1;
                continue;
            }
            if (!from_text && !from_section) continue;
            if (relative && text_based && start && from_text && from_section) continue;
            if (from_section && (!from_text || relative)) value += start;
            uint8_t name[22];
            memcpy(name, record, 8);
            if (flags & LONG_NAME) memcpy(name + 8, record + SLOT, SLOT);
            xxemul_m68k_add_label(e, base + value, scope, name, (flags & LONG_NAME) ? sizeof(name) : 8);
        }
    }
    xxemul_m68k_finish_labels(e);
}

uint32_t atari_program_size(const uint8_t *image, size_t size)
{
    uint64_t end, total;
    if (size < 28 || get16(image) != 0x601a) return 0;
    end = UINT64_C(28) + get32(image + 2) + get32(image + 6) + get32(image + 14);
    total = (uint64_t)get32(image + 2) + get32(image + 6) + get32(image + 10);
    if (get32(image + 2) < 2 || end > size || total > 0x3f0000) return 0;
    return (uint32_t)total;
}

int atari_program_load(xxemul_atari *at, uint32_t basepage, const uint8_t *image, size_t size, int labels)
{
    uint32_t text = get32(image + 2), data = get32(image + 6), bss = get32(image + 10), symbols = get32(image + 14), base = basepage + 256;
    uint8_t *memory = atari_memory(at, basepage, 256 + text + data + bss, 1), *bp = memory;
    size_t end = 28 + (size_t)text + data + symbols;
    if (!memory) return 0;
    memcpy(memory + 256, image + 28, text + data);
    memset(memory + 256 + text + data, 0, bss);
    if (!get16(image + 26) && !relocate(memory + 256, base, text + data, image + end, size - end)) return 0;
    if (labels && !get32(image + 18)) /* Conventional TOS, not a MiNT/GNU symbol table. */
        atari_labels(at->e, base, image + 28 + text + data, symbols, text, data, bss);
    put32(bp + 8, base);
    put32(bp + 12, text);
    put32(bp + 16, base + text);
    put32(bp + 20, data);
    put32(bp + 24, base + text + data);
    put32(bp + 28, bss);
    return 1;
}

static int is_rom(const uint8_t *image, size_t size)
{
    return (size == 0x30000 || size == 0x40000) && (get16(image) == 0x602e || get16(image) == 0x601e) &&
           (get32(image + 8) == (size == 0x30000 ? 0xfc0000u : 0xe00000u));
}

int xxemul_atari_image_kind(const void *image, size_t size)
{
    const uint8_t *p = (const uint8_t *)image;
    atari_disk disk;
    if (!p || size < 28) return XXEMUL_ATARI_UNKNOWN;
    if (is_rom(p, size)) return XXEMUL_ATARI_ROM;
    if (atari_program_size(p, size)) return XXEMUL_ATARI_PROGRAM;
    if (get16(p) != 0x0e0f && (size < 300000 || size % 512)) return XXEMUL_ATARI_UNKNOWN;
    if (!atari_disk_load(&disk, p, size)) return XXEMUL_ATARI_UNKNOWN;
    atari_disk_free(&disk);
    return XXEMUL_ATARI_DISK;
}

static int set_rom(xxemul_atari *at, const uint8_t *image, size_t size)
{
    uint8_t *rom = malloc(size);
    if (!rom) return 0;
    memcpy(rom, image, size);
    free(at->rom);
    at->rom = rom;
    at->rom_size = (uint32_t)size;
    at->rom_base = size == 0x30000 ? 0xfc0000 : 0xe00000;
    return 1;
}

/* As after a warm reset: the ROM trusts these and skips the memory test. */
static void rom_reset(xxemul_atari *at)
{
    uint8_t *ram = at->e->region_data;
    memset(ram, 0, at->h.ram_size);
    put32(ram + 0x420, 0x752019f3);
    put32(ram + 0x43a, 0x237698aa);
    put32(ram + 0x51a, 0x5555aaaa);
    put32(ram + 0x42e, at->h.ram_size);
    ram[0x424] = at->h.ram_size >= 0x400000 ? 0x0a : at->h.ram_size >= 0x200000 ? 0x08 : at->h.ram_size > 0x80000 ? 0x05 : 0x04;
    atari_reset(at);
    at->h.memctrl = ram[0x424];
    at->e->m68k.sr = 0x2700;
    at->e->m68k.a[7] = at->e->m68k.ssp = get32(at->rom);
    at->e->m68k.pc = get32(at->rom + 4);
}

xxemul *xxemul_load_atarist(const uint8_t *image, size_t size, xxemul_status *status)
{
    int kind = xxemul_atari_image_kind(image, size);
    xxemul_atari *at;
    xxemul *e;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (kind == XXEMUL_ATARI_UNKNOWN) return NULL;
    e = xxemul_create_empty(XXEMUL_ARCH_M68K, XXEMUL_MODE_M68K_68000, 0, 0x400000, status);
    if (!e) return NULL;
    e->atari = at = calloc(1, sizeof(*at));
    if (!at) goto no_memory;
    at->e = e;
    at->exit_code = -1;
    at->terminal = XXEMUL_STATUS_OK;
    at->kind = kind;
    at->h.ram_size = 0x400000;
    atari_reset(at);
    if (kind == XXEMUL_ATARI_ROM) {
        if (!set_rom(at, image, size)) goto no_memory;
        rom_reset(at);
    } else if (kind == XXEMUL_ATARI_DISK) {
        if (!atari_disk_load(&at->disk[0], image, size)) goto no_memory;
    } else {
        at->image = malloc(size);
        if (!at->image) goto no_memory;
        memcpy(at->image, image, size);
        at->image_size = size;
    }
    if (kind != XXEMUL_ATARI_ROM && !atari_tos_create(at)) {
        xxemul_destroy(e);
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    *status = XXEMUL_STATUS_OK;
    return e;
no_memory:
    xxemul_destroy(e);
    *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    return NULL;
}

xxemul_status xxemul_atari_set_rom(xxemul *e, const void *image, size_t size)
{
    const uint8_t *p = (const uint8_t *)image;
    if (!e || !e->atari || e->atari->started || e->in_step || !image) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (size < 28 || !is_rom(p, size)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!set_rom(e->atari, p, size)) return XXEMUL_STATUS_OUT_OF_MEMORY;
    atari_tos_destroy(e->atari);
    rom_reset(e->atari);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_atari_set_monochrome(xxemul *e, int enabled)
{
    if (!e || !e->atari || e->atari->started || e->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->atari->h.mono = (uint8_t)!!enabled;
    if (e->atari->rom) rom_reset(e->atari);
    else {
        atari_tos_destroy(e->atari);
        atari_reset(e->atari);
        if (!atari_tos_create(e->atari)) return XXEMUL_STATUS_INVALID_IMAGE;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_atari_insert_disk(xxemul *e, unsigned drive, const char *path, int writable)
{
    xxemul_atari *at;
    xx_io_device *file;
    atari_disk disk;
    uint8_t *data = NULL;
    int64_t size;
    int ok = 0;
    if (!e || !e->atari || drive > 1 || e->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    at = e->atari;
    memset(&disk, 0, sizeof(disk));
    if (path) {
        file = xxemul_host_file_open(path, "rb");
        if (!file) return XXEMUL_STATUS_ADDRESS_FAULT;
        size = xx_io_size(file);
        if (size >= 512 && size <= 4 * 1024 * 1024 && (data = malloc((size_t)size)) != NULL)
            ok = xx_io_read(file, data, (size_t)size) == (ssize_t)size && atari_disk_load(&disk, data, (size_t)size);
        xx_io_close(file);
        free(data);
        if (!ok) return XXEMUL_STATUS_INVALID_IMAGE;
        disk.path = malloc(strlen(path) + 1);
        if (!disk.path) {
            atari_disk_free(&disk);
            return XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        strcpy(disk.path, path);
        disk.writable = (uint8_t)(writable && !disk.msa);
    }
    if (!atari_disk_save(&at->disk[drive])) { /* its changes would be lost */
        atari_disk_free(&disk);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    disk.changed = at->h.clock + ATARI_CLOCK / 2;
    disk.head = at->disk[drive].head;
    atari_tos_disk_changed(at, drive);
    atari_disk_free(&at->disk[drive]);
    at->disk[drive] = disk;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_atari_mount(xxemul *e, char letter, const char *directory)
{
    if (letter >= 'a' && letter <= 'z') letter = (char)(letter - 32);
    if (!e || !e->atari || !e->atari->tos || letter < 'A' || letter > 'P' || !directory || e->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return atari_tos_mount(e->atari, (unsigned)(letter - 'A'), directory) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

xxemul_status xxemul_atarist_start(xxemul *e, const char *program, const char *workdir, int argc, const char *const *argv)
{
    xxemul_atari *at = e->atari;
    if (!at || at->started) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (at->tos && !atari_tos_start(at, program, workdir, argc, argv)) return at->terminal != XXEMUL_STATUS_OK ? at->terminal : XXEMUL_STATUS_INVALID_ARGUMENT;
    at->started = 1;
    return XXEMUL_STATUS_OK;
}

void xxemul_atari_destroy(xxemul_atari *at)
{
    if (!at) return;
    atari_tos_destroy(at);
    for (unsigned i = 0; i < 2; ++i) atari_disk_free(&at->disk[i]);
    free(at->rom);
    free(at->image);
    free(at);
}

int xxemul_atari_exit_code(const xxemul_atari *at) { return at->exit_code; }
const char *xxemul_atari_error(const xxemul_atari *at) { return at->error[0] ? at->error : NULL; }
int xxemul_atari_console(const xxemul_atari *at) { return at->tos ? atari_tos_console(at) : 0; }

int xxemul_atari_trap(xxemul *e, uint32_t vector, uint16_t opcode)
{
    (void)vector;
    return e->atari->tos && (opcode & 0xff00u) == ATARI_CALL ? atari_tos_call(e->atari, opcode) : 0;
}
