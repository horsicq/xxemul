/* SPDX-License-Identifier: MIT */
/* Tells CP/M programs from DOS ones: the code is followed from the entry point
 * once as 8080/Z80 and once as x86 code, and the way that calls its operating
 * system is the right one. Searching the bytes alone is not enough, as INT 21h
 * and CALL 0005h both turn up in the data and in the code of the other one. */
#include "com_kind.h"

#include <stdlib.h>
#include <string.h>

#define COM_BASE 0x100u
#define COM_LIMIT 0xff00u /* the largest program */
#define COM_STEPS 6000u
#define COM_WAYS 512u

typedef struct com_state {
    const uint8_t *image;
    uint32_t size;
    com_walk *walk;
    uint16_t ways[COM_WAYS]; /* places still to follow */
    unsigned way_count;
    uint8_t seen[COM_LIMIT / 8u];
} com_state;

static unsigned com_byte(const com_state *s, uint32_t at)
{
    return at < s->size ? s->image[at] : 0u;
}

static unsigned com_word(const com_state *s, uint32_t at)
{
    return com_byte(s, at) | com_byte(s, at + 1u) << 8;
}

/* `address` is one of the guest. */
static void com_go(com_state *s, unsigned address)
{
    address &= 0xffffu;
    if (address < COM_BASE || address - COM_BASE >= s->size) ++s->walk->bad;
    else if (s->way_count < COM_WAYS) s->ways[s->way_count++] = (uint16_t)(address - COM_BASE);
}

/* The next instruction, or 0 when this way joins a known one or ends. */
static int com_visit(com_state *s, uint32_t at)
{
    if (at >= s->size) {
        ++s->walk->bad;
        return 0;
    }
    if (s->seen[at / 8u] & (1u << (at % 8u))) return 0;
    s->seen[at / 8u] |= (uint8_t)(1u << (at % 8u));
    return ++s->walk->steps <= COM_STEPS;
}

static unsigned z80_length(unsigned op)
{
    if (op == 0xc3u || op == 0xcdu || (op & 0xc7u) == 0xc2u || (op & 0xc7u) == 0xc4u || (op & 0xcfu) == 0x01u || (op & 0xe7u) == 0x22u) return 3u;
    if ((op & 0xc7u) == 0x06u || (op & 0xc7u) == 0xc6u || op == 0xd3u || op == 0xdbu || op == 0xcbu || op == 0x10u || op == 0x18u || (op & 0xe7u) == 0x20u) return 2u;
    return 1u;
}

static void z80_follow(com_state *s, uint32_t at)
{
    int leaves = 0; /* C is 0: the system call ends the program */
    while (com_visit(s, at)) {
        unsigned op = com_byte(s, at), length = z80_length(op), target;
        if (op == 0xddu || op == 0xfdu) {
            const unsigned next = com_byte(s, at + 1u);
            if (next == 0xe9u) return;
            if (next == 0xddu || next == 0xfdu || next == 0xedu) ++s->walk->bad;
            length = next == 0xcbu || next == 0x36u ? 4u
                   : next != 0x76u && ((next & 0xc7u) == 0x46u || (next & 0xf8u) == 0x70u || (next & 0xc7u) == 0x86u || next == 0x34u || next == 0x35u) ? 3u
                   : 1u + z80_length(next);
        } else if (op == 0xedu) {
            const unsigned next = com_byte(s, at + 1u);
            length = (next & 0xc7u) == 0x43u ? 4u : 2u;
            if ((next & 0xc0u) != 0x40u && (next & 0xe4u) != 0xa0u) ++s->walk->bad;
            if ((next & 0xc7u) == 0x45u) return; /* RETN, RETI */
        }
        target = com_word(s, at + 1u);
        switch (op) {
        case 0x0eu: leaves = com_byte(s, at + 1u) == 0u; break;
        case 0x18u: com_go(s, COM_BASE + at + 2u + (unsigned)(int)(int8_t)com_byte(s, at + 1u)); return;
        case 0x10u: case 0x20u: case 0x28u: case 0x30u: case 0x38u: com_go(s, COM_BASE + at + 2u + (unsigned)(int)(int8_t)com_byte(s, at + 1u)); break;
        case 0x76u: ++s->walk->bad; break; /* HALT */
        case 0xc3u:
            if (target == 5u || target == 0u) ++s->walk->calls;
            else com_go(s, target);
            return;
        case 0xcdu:
            if (target == 5u) {
                ++s->walk->calls;
                if (leaves) return;
            } else if (target == 0u) {
                ++s->walk->calls;
                return;
            } else com_go(s, target);
            break;
        case 0xc7u: case 0xc9u: case 0xe9u: return; /* RST 0, RET, JP (HL) */
        default:
            if ((op & 0xc7u) == 0xc2u || (op & 0xc7u) == 0xc4u) {
                if (target == 5u || target == 0u) ++s->walk->calls;
                else com_go(s, target);
            }
        }
        at += length;
    }
}

/* The bytes of an operand: the ModRM byte and its displacement. */
static unsigned x86_operand(const com_state *s, uint32_t at)
{
    const unsigned modrm = com_byte(s, at), mod = modrm >> 6;
    return mod == 1u ? 2u : mod == 2u || (mod == 0u && (modrm & 7u) == 6u) ? 3u : 1u;
}

static void x86_follow(com_state *s, uint32_t at)
{
    int leaves = 0; /* AH is 4Ch or 0 */
    while (com_visit(s, at)) {
        const uint32_t start = at;
        unsigned op = com_byte(s, at), wide = 2u, reg, length;
        while ((op & 0xe7u) == 0x26u || op == 0xf0u || op == 0xf2u || op == 0xf3u || (op >= 0x64u && op <= 0x67u)) {
            if (op == 0x66u) wide = 4u;
            if (op == 0xf0u || op == 0x67u || at - start > 3u) ++s->walk->bad;
            if (at - start > 3u) return;
            op = com_byte(s, ++at);
        }
        reg = com_byte(s, at + 1u) >> 3 & 7u;
        length = 1u;
        if (op < 0x40u) {
            const unsigned low = op & 7u;
            if (op == 0x0fu) {
                const unsigned next = com_byte(s, at + 1u);
                if ((next & 0xf0u) == 0x80u) {
                    com_go(s, COM_BASE + at + 4u + com_word(s, at + 2u));
                    length = 4u;
                } else if (next >= 0x90u && next < 0xd0u) {
                    length = (next & 7u) < 3u && (next & 0xf0u) == 0xa0u ? 2u : 2u + x86_operand(s, at + 2u);
                    if (next == 0xa4u || next == 0xacu || next == 0xbau) ++length;
                } else {
                    ++s->walk->bad;
                    return;
                }
            } else length = low < 4u ? 1u + x86_operand(s, at + 1u) : low == 4u ? 2u : low == 5u ? 1u + wide : 1u;
        } else if (op < 0x62u) length = 1u;
        else if (op < 0x64u) {
            ++s->walk->bad; /* BOUND, ARPL */
            length = 1u + x86_operand(s, at + 1u);
        } else if (op < 0x70u) length = op == 0x68u ? 1u + wide : op == 0x69u ? 1u + x86_operand(s, at + 1u) + wide : op == 0x6au ? 2u : op == 0x6bu ? 2u + x86_operand(s, at + 1u) : 1u;
        else if (op < 0x80u || (op >= 0xe0u && op < 0xe4u)) {
            com_go(s, COM_BASE + at + 2u + (unsigned)(int)(int8_t)com_byte(s, at + 1u));
            length = 2u;
        } else if (op < 0x90u) length = 1u + x86_operand(s, at + 1u) + (op == 0x81u ? wide : op < 0x84u ? 1u : 0u);
        else if (op < 0xa0u) length = op == 0x9au ? 5u : 1u;
        else if (op < 0xb0u) length = op < 0xa4u ? 3u : op == 0xa8u ? 2u : op == 0xa9u ? 1u + wide : 1u;
        else if (op < 0xc0u) {
            length = op < 0xb8u ? 2u : 1u + wide;
            if (op == 0xb4u) leaves = com_byte(s, at + 1u) == 0x4cu || com_byte(s, at + 1u) == 0u;
            if (op == 0xb8u) leaves = com_byte(s, at + 2u) == 0x4cu;
        } else switch (op) {
        case 0xc0u: case 0xc1u: case 0xc6u: length = 2u + x86_operand(s, at + 1u); break;
        case 0xc7u: length = 1u + x86_operand(s, at + 1u) + wide; break;
        case 0xc4u: case 0xc5u:
            if (com_byte(s, at + 1u) >= 0xc0u) ++s->walk->bad;
            length = 1u + x86_operand(s, at + 1u);
            break;
        case 0xc8u: length = 4u; break;
        case 0xc2u: case 0xc3u: case 0xcau: case 0xcbu: case 0xcfu: case 0xeau: return;
        case 0xcdu: {
            const unsigned number = com_byte(s, at + 1u);
            length = 2u;
            if (number == 5u && com_byte(s, at + 2u) == 0u) { /* this is CALL 5 of CP/M */
                ++s->walk->bad;
                return;
            }
            if (number == 0x20u || number == 0x27u) {
                ++s->walk->calls;
                return;
            }
            if (number == 0x21u) {
                ++s->walk->calls;
                if (leaves) return;
            } else if (number < 0x10u || (number > 0x1cu && number < 0x25u)) ++s->walk->bad;
            break;
        }
        case 0xd4u: case 0xd5u: case 0xe4u: case 0xe5u: case 0xe6u: case 0xe7u: length = 2u; break;
        case 0xe8u: com_go(s, COM_BASE + at + 3u + com_word(s, at + 1u)); length = 3u; break;
        case 0xe9u: com_go(s, COM_BASE + at + 3u + com_word(s, at + 1u)); return;
        case 0xebu: com_go(s, COM_BASE + at + 2u + (unsigned)(int)(int8_t)com_byte(s, at + 1u)); return;
        case 0xd6u: case 0xf1u: case 0xf4u: ++s->walk->bad; break;
        case 0xf6u: case 0xf7u: length = 1u + x86_operand(s, at + 1u) + (reg < 2u ? (op == 0xf6u ? 1u : wide) : 0u); break;
        case 0xfeu: case 0xffu:
            if (reg == 7u || (op == 0xfeu && reg > 1u)) {
                ++s->walk->bad;
                return;
            }
            if (reg == 4u || reg == 5u) return;
            length = 1u + x86_operand(s, at + 1u);
            break;
        default:
            if (op < 0xe0u) length = op == 0xccu || op == 0xceu || op == 0xc9u || op == 0xd7u ? 1u : 1u + x86_operand(s, at + 1u);
        }
        at += length;
    }
}

static void com_walk_all(const uint8_t *image, size_t size, com_walk *walk, void (*follow)(com_state *, uint32_t))
{
    com_state *s = (com_state *)calloc(1u, sizeof(*s));
    memset(walk, 0, sizeof(*walk));
    if (s == NULL) return;
    s->image = image;
    s->size = size > COM_LIMIT ? COM_LIMIT : (uint32_t)size;
    s->walk = walk;
    com_go(s, COM_BASE);
    while (s->way_count && walk->steps <= COM_STEPS) follow(s, s->ways[--s->way_count]);
    free(s);
}

void com_walk_cpm(const uint8_t *image, size_t size, com_walk *walk) { com_walk_all(image, size, walk, z80_follow); }
void com_walk_dos(const uint8_t *image, size_t size, com_walk *walk) { com_walk_all(image, size, walk, x86_follow); }

/* Common first instructions of CP/M programs that no DOS program starts with. */
static int cpm_start(const uint8_t *image) /* four bytes */
{
    static const struct { uint8_t length, bytes[4]; } starts[] = {
        {3u, {0x2au, 0x06u, 0x00u}},        /* LD HL, (6): the end of the memory */
        {4u, {0xedu, 0x7bu, 0x06u, 0x00u}}, /* LD SP, (6) */
        {2u, {0xddu, 0x21u}},               /* LD IX, n */
        {2u, {0xfdu, 0x21u}},               /* LD IY, n */
        {3u, {0x00u, 0x00u, 0x00u}},        /* NOP; for x86 it changes memory */
        {1u, {0xc3u}},                      /* JP n; for x86 it returns at once */
        {1u, {0xc9u}}                       /* RET; for x86 LEAVE */
    };
    size_t i;
    for (i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i)
        if (!memcmp(image, starts[i].bytes, starts[i].length)) return 1;
    return 0;
}

/* Microsoft's linker for CP/M puts this before a program for another address
 * (all of BASCOM and COBOL): it moves the program there and jumps to it, which
 * the walk cannot follow. LD HL, to; LD BC, size; LD DE, 180h; the loop; JP. */
static int cpm_mover(const uint8_t *image, size_t size)
{
    static const uint8_t code[] = {0x11u, 0x80u, 0x01u, 0x09u, 0xebu, 0x09u, 0x03u, 0x7eu, 0x12u, 0x2bu, 0x1bu, 0x0bu, 0x78u, 0xb1u, 0xc2u, 0x0du, 0x01u, 0xc3u};
    return size >= 6u + sizeof(code) && image[0] == 0x21u && image[3] == 0x01u && !memcmp(image + 6, code, sizeof(code));
}

int com_is_cpm(const uint8_t *image, size_t size)
{
    com_walk cpm, dos;
    if (image == NULL || size < 4u || size > COM_LIMIT) return 0;
    if (cpm_start(image) || cpm_mover(image, size)) return 1;
    com_walk_cpm(image, size, &cpm);
    if (cpm.calls == 0u) return 0;
    com_walk_dos(image, size, &dos);
    /* Some CP/M programs begin with a few x86 instructions that only say so to a
     * DOS user. A program made for both systems has real code for DOS too. */
    return dos.calls == 0u || (dos.steps <= 12u && cpm.steps >= 200u && cpm.calls > dos.calls);
}
