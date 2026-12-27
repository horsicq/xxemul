/* SPDX-License-Identifier: MIT
 * The names of the Windows versions a guest can run under, for the command
 * line, the options file and the Options window. */
#ifndef CX_WINDOWS_VERSIONS_H
#define CX_WINDOWS_VERSIONS_H

#include "guest_machine.h"

#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
#include <string.h>

#define CX_HAS_WINDOWS_VERSION 1
enum { WINDOWS_VERSION_COUNT = 7 };
/* Both lists are indexed by xxemul_windows_version. */
static const char *const windows_version_names[WINDOWS_VERSION_COUNT] = {"default", "win95", "win98", "winxp", "win7", "win10", "win11"};

static inline int windows_version_parse(const char *name, xxemul_windows_version *version)
{
    for (int i = 0; i < WINDOWS_VERSION_COUNT; ++i)
        if (!strcmp(name, windows_version_names[i])) {
            *version = (xxemul_windows_version)i;
            return 1;
        }
    return 0;
}
#endif

#endif
