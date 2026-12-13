/* SPDX-License-Identifier: MIT */
#include "xxemul_os2_module_file.h"
#include "../xxemul_host_path.h"
#include <xxfclib/io/xx_io.h>
#include <stdlib.h>
#include <string.h>

enum { OS2_MODULE_LIMIT = 64 * 1024 * 1024, OS2_LX_HEADER_SIZE = 0xc4 };

static uint32_t read32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8u | (uint32_t)p[2] << 16u | (uint32_t)p[3] << 24u;
}

void xxemul_os2_module_file_close(xxemul_os2_module_file *file)
{
    if (!file) return;
    free(file->bytes);
    file->bytes = NULL;
    file->size = 0u;
}

xxemul_status xxemul_os2_module_file_read(const char *workdir, const char *name, xxemul_os2_module_file *file)
{
    char root[4096], path[4096], component[260];
    size_t length;
    int64_t size;
    uint32_t offset, flags;
    xx_io_device *io;
    uint8_t *bytes;
    if (!file) return XXEMUL_STATUS_INVALID_ARGUMENT;
    file->bytes = NULL;
    file->size = 0u;
    if (!workdir || !name || !(length = strlen(name)) || length > sizeof(component) - 5u ||
        !strcmp(name, ".") || strstr(name, "..")) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 33u || c >= 127u || strchr("\\/:*?\"<>|", c)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    memcpy(component, name, length + 1u);
    if (!strchr(component, '.')) memcpy(component + length, ".DLL", 5u);
    if (!xxemul_host_root_path(root, sizeof(root), workdir) ||
        xxemul_host_resolve(root, component, path, sizeof(path), 0)) return XXEMUL_STATUS_IO_ERROR;
    io = xxemul_host_file_open(path, "rb");
    if (!io) return XXEMUL_STATUS_IO_ERROR;
    size = xx_io_size(io);
    if (size < OS2_LX_HEADER_SIZE || size > OS2_MODULE_LIMIT) { xx_io_close(io); return XXEMUL_STATUS_INVALID_IMAGE; }
    bytes = (uint8_t *)malloc((size_t)size);
    if (!bytes) { xx_io_close(io); return XXEMUL_STATUS_OUT_OF_MEMORY; }
    if (!xx_io_read_at(io, 0, bytes, (size_t)size)) { xx_io_close(io); free(bytes); return XXEMUL_STATUS_IO_ERROR; }
    xx_io_close(io);
    offset = 0u;
    if (bytes[0] == 'M' && bytes[1] == 'Z') {
        if ((size_t)size < 64u) { free(bytes); return XXEMUL_STATUS_INVALID_IMAGE; }
        offset = read32(bytes + 0x3cu);
    }
    if (offset > (size_t)size || (size_t)size - offset < OS2_LX_HEADER_SIZE ||
        bytes[offset] != 'L' || bytes[offset + 1u] != 'X' || bytes[offset + 2u] || bytes[offset + 3u] ||
        read32(bytes + offset + 4u) || bytes[offset + 9u] || bytes[offset + 8u] < 2u || bytes[offset + 8u] > 4u ||
        bytes[offset + 0xau] != 1u || bytes[offset + 0xbu]) { free(bytes); return XXEMUL_STATUS_INVALID_IMAGE; }
    flags = read32(bytes + offset + 0x10u);
    if ((flags & 0x38000u) != 0x8000u || (flags & 0x2000u)) { free(bytes); return XXEMUL_STATUS_UNSUPPORTED_IMAGE; }
    file->bytes = bytes;
    file->size = (size_t)size;
    return XXEMUL_STATUS_OK;
}
