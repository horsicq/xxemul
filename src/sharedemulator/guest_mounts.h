/* Host folders mounted into a guest: which names each guest system uses.
 *
 * guest_options.mounts[] has one slot per drive letter (0 = A). DOS, Windows
 * and OS/2 guests see slot 3 as D:, CP/M as D:, Unix guests as /mnt/d and
 * AmigaDOS guests as the volume DH1:. A backend skips slots it has no name for. */
#ifndef CX_GUEST_MOUNTS_H
#define CX_GUEST_MOUNTS_H

#include "guest_machine.h"

#include <stdio.h>
#include <string.h>

typedef enum guest_mount_style {
    GUEST_MOUNTS_ANY,    /* universal emulator, no program chosen yet */
    GUEST_MOUNTS_DRIVES, /* D: to Z:; C: is the program folder */
    GUEST_MOUNTS_CPM,    /* B: to P:; A: is the program folder */
    GUEST_MOUNTS_UNIX,   /* /mnt/c to /mnt/z */
    GUEST_MOUNTS_AMIGA,  /* DH1: to DH9: */
    GUEST_MOUNTS_ATARI   /* D: to P:; A: and B: are floppies, C: is the program folder */
} guest_mount_style;

#ifdef CX_HAS_FOLDER_MOUNTS

#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2)
#define GUEST_MOUNT_STYLE(options) GUEST_MOUNTS_DRIVES
#elif defined(CX_NATIVE_ATARIST)
#define GUEST_MOUNT_STYLE(options) GUEST_MOUNTS_ATARI
#elif defined(CX_RETRO_CPM)
#define GUEST_MOUNT_STYLE(options) GUEST_MOUNTS_CPM
#elif defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS)
#define GUEST_MOUNT_STYLE(options) GUEST_MOUNTS_UNIX
#elif defined(CX_NATIVE_AMIGAOS)
#define GUEST_MOUNT_STYLE(options) GUEST_MOUNTS_AMIGA
#else
/* guest_dispatch.c: decided by the image format of options->path. */
guest_mount_style guest_program_mount_style(const guest_options *options);
#define GUEST_MOUNT_STYLE(options) guest_program_mount_style(options)
#endif

static inline int guest_mount_valid(guest_mount_style style, size_t slot)
{
    switch (style) {
    case GUEST_MOUNTS_ANY:
    case GUEST_MOUNTS_DRIVES: return slot >= 3u && slot < 26u;
    case GUEST_MOUNTS_CPM: return slot >= 1u && slot < 16u;
    case GUEST_MOUNTS_UNIX: return slot >= 2u && slot < 26u;
    case GUEST_MOUNTS_AMIGA: return slot >= 3u && slot < 12u;
    case GUEST_MOUNTS_ATARI: return slot >= 3u && slot < 16u;
    }
    return 0;
}

/* The name the guest uses, e.g. "D:", "/mnt/d" or "DH1:". */
static inline void guest_mount_name(guest_mount_style style, size_t slot, char *name, size_t size)
{
    if (style == GUEST_MOUNTS_UNIX) snprintf(name, size, "/mnt/%c", (int)('a' + slot));
    else if (style == GUEST_MOUNTS_AMIGA) snprintf(name, size, "DH%u:", (unsigned)(slot - 2u));
    else if (style == GUEST_MOUNTS_ANY) snprintf(name, size, "%c: (/mnt/%c)", (int)('A' + slot), (int)('a' + slot));
    else snprintf(name, size, "%c:", (int)('A' + slot));
}

/* Parse "X=DIR", where X is a drive letter or the guest's own name for the
 * mount ("D:", "/mnt/d", "DH1"). Returns the slot, or -1. */
static inline int guest_mount_parse(guest_mount_style style, const char *text, const char **directory)
{
    const char *equals = strchr(text, '=');
    size_t length = equals ? (size_t)(equals - text) : 0u;
    if (!length || !equals[1]) return -1;
    *directory = equals + 1;
    if (length > 1u && text[length - 1u] == ':') --length;
    for (size_t slot = 0; slot < 26u; ++slot) {
        char name[32];
        size_t i, name_length;
        if (!guest_mount_valid(style, slot)) continue;
        if (length == 1u && (text[0] == (char)('A' + slot) || text[0] == (char)('a' + slot))) return (int)slot;
        guest_mount_name(style, slot, name, sizeof(name));
        name_length = strlen(name);
        if (name[name_length - 1u] == ':') --name_length;
        if (name_length != length) continue;
        for (i = 0; i < length; ++i) {
            char a = text[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
        }
        if (i == length) return (int)slot;
    }
    return -1;
}

#endif /* CX_HAS_FOLDER_MOUNTS */
#endif
