/* Atari ST GEMDOS programs. Guest addresses are offsets in a flat 4 MiB TPA. */
#include "xxemul_internal.h"
#include <xxemul/xxemul_atarist.h>
#include <string.h>

enum { BASEPAGE = 0x10000, TEXT = BASEPAGE + 256, TOP = 0x400000 };

static uint16_t word(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)word(p) << 16) | word(p + 2);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int relocate(uint8_t *text, uint32_t length, const uint8_t *p, size_t remaining)
{
    uint32_t offset;
    if (remaining < 4) return 0;
    offset = get32(p);
    if (!offset) return 1;
    p += 4;
    remaining -= 4;
    for (;;) {
        if ((offset & 1) || offset > length || length - offset < 4) return 0;
        if (text) put32(text + offset, get32(text + offset) + TEXT);
        /* A delta of 1 contributes 254 bytes, but does not patch a word.
         * Check the total distance, since 1,2 denotes a valid 256-byte gap. */
        const uint32_t previous = offset;
        if (!remaining) return 0;
        if (!*p) return 1;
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
    return stream && relocate(NULL, length, (const uint8_t *)stream, size);
}

xxemul *xxemul_load_atarist(const uint8_t *image, size_t size, xxemul_status *status)
{
    uint32_t text, data, bss;
    uint64_t end;
    uint8_t *bp;
    xxemul *e;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (size < 28 || word(image) != 0x601a) return NULL;
    text = get32(image + 2);
    data = get32(image + 6);
    bss = get32(image + 10);
    end = UINT64_C(28) + text + data + get32(image + 14);
    if (text < 2 || end > size || (uint64_t)text + data + bss > TOP - TEXT - 4096) return NULL;
    e = xxemul_create_empty(XXEMUL_ARCH_M68K, XXEMUL_MODE_M68K_68000, 0, TOP, status);
    if (!e) return NULL;
    memcpy(e->region_data + TEXT, image + 28, text + data);
    if (!word(image + 26) && !relocate(e->region_data + TEXT, text + data, image + end, size - (size_t)end)) {
        xxemul_destroy(e);
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    bp = e->region_data + BASEPAGE;
    put32(bp, BASEPAGE);
    put32(bp + 4, TOP);
    put32(bp + 8, TEXT);
    put32(bp + 12, text);
    put32(bp + 16, TEXT + text);
    put32(bp + 20, data);
    put32(bp + 24, TEXT + text + data);
    put32(bp + 28, bss);
    put32(bp + 32, BASEPAGE + 128);
    put32(bp + 44, BASEPAGE - 2); /* empty environment */
    put32(e->region_data + TOP - 4, BASEPAGE);
    e->m68k.pc = TEXT;
    e->m68k.a[7] = e->m68k.usp = TOP - 8;
    e->m68k.sr = 0;
    e->atari_loaded = 1;
    e->atari_exit = -1;
    *status = XXEMUL_STATUS_OK;
    return e;
}

static xxemul_status gemdos(xxemul *e, uint32_t vector, uint16_t opcode, void *context)
{
    uint32_t sp = e->m68k.a[7], address;
    const uint8_t *p, *end;
    (void)opcode;
    (void)context;
    if (vector != 33) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((sp & 1) || sp > TOP - 2) goto bad_pointer;
    p = e->region_data + sp;
    switch (word(p)) {
        case 0: /* Pterm0 */
            e->atari_exit = 0;
            break;
        case 0x4c: /* Pterm */
            if (sp > TOP - 4) goto bad_pointer;
            e->atari_exit = word(p + 2);
            break;
        case 2: /* Cconout */
            if (sp > TOP - 4) goto bad_pointer;
            xxemul_emit_output(e, 1, p + 3, 1);
            e->m68k.d[0] = 0;
            break;
        case 9: /* Cconws */
            if (sp > TOP - 6) goto bad_pointer;
            address = get32(p + 2);
            if (address >= TOP) goto bad_pointer;
            p = e->region_data + address;
            end = memchr(p, 0, TOP - address);
            if (!end) goto bad_pointer;
            xxemul_emit_output(e, 1, p, (size_t)(end - p));
            e->m68k.d[0] = 0;
            break;
        default:
            e->m68k.d[0] = (uint32_t)-32; /* EINVFN */
            break;
    }
    return XXEMUL_STATUS_OK;
bad_pointer:
    e->m68k.d[0] = (uint32_t)-40; /* EIMBA */
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_atarist_start(xxemul *e, int argc, const char *const *argv)
{
    uint8_t tail[128] = {0};
    size_t used = 0;
    int i;
    if (!e->atari_loaded || e->m68k_trap_hook) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (i = 1; i < argc; ++i) {
        size_t length;
        if (!argv[i]) return XXEMUL_STATUS_INVALID_ARGUMENT;
        length = strlen(argv[i]);
        if (i > 1 && used < 126) tail[++used] = ' ';
        else if (i > 1) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (length > 126 - used) return XXEMUL_STATUS_INVALID_ARGUMENT;
        memcpy(tail + used + 1, argv[i], length);
        used += length;
    }
    tail[0] = (uint8_t)used;
    tail[used + 1] = 13;
    memcpy(e->region_data + BASEPAGE + 128, tail, sizeof(tail));
    e->m68k_trap_hook = gemdos;
    return XXEMUL_STATUS_OK;
}
