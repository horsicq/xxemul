/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_MODULE_FILE_H
#define XXEMUL_OS2_MODULE_FILE_H

#include <xxemul/xxemul.h>
#include <stddef.h>
#include <stdint.h>

/* A bounded, owned copy of one LX library file. Reading a file does not
 * map its objects, resolve imports, or run its initializer. */
typedef struct xxemul_os2_module_file {
    uint8_t *bytes;
    size_t size;
} xxemul_os2_module_file;

/* Resolve a module basename under the configured host working directory.
 * Path separators, drive names and traversal are not accepted. The caller
 * must release a successful result with xxemul_os2_module_file_close before
 * passing that result to another read. */
xxemul_status xxemul_os2_module_file_read(const char *workdir, const char *name,
                                           xxemul_os2_module_file *file);
void xxemul_os2_module_file_close(xxemul_os2_module_file *file);

#endif
