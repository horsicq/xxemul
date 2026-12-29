/* SPDX-License-Identifier: MIT */
#include "xxemul_internal.h"
#include "../xxemul_host_path.h"
#include "xxemul_state.h"

#include <stdio.h>

#define FLOPPY_SECTOR_SIZE 512u

static uint16_t floppy_read_word(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8u));
}

static void floppy_write_word(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8u);
}

xxemul_status xxemul_dos_attach_floppy(xxemul *emulator, char drive, const char *path)
{
    char host[4096];
    xx_io_device *image;
    int64_t size;
    if (!emulator || !emulator->dos_mode || emulator->in_step || (drive != 'A' && drive != 'B') || !path)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    size_t length = strlen(path);
    if (length >= sizeof(host)) return XXEMUL_STATUS_IO_ERROR;
    memcpy(host, path, length + 1u);
    if (xxemul_host_path_kind(host) != 1)
        return XXEMUL_STATUS_IO_ERROR;
    image = xxemul_host_file_open(host, "r+b");
    if (!image) return XXEMUL_STATUS_IO_ERROR;
    size = xx_io_total_size(image);
    if (size != 360 * 1024 && size != 720 * 1024 && size != 1200 * 1024 && size != 1440 * 1024) {
        xx_io_close(image);
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    xx_io_device *previous = emulator->dos_floppy[drive - 'A'];
    emulator->dos_floppy[drive - 'A'] = image;
    xxemul_dos_files_note_floppy(emulator, (unsigned)(drive - 'A'), path); /* a save-state re-attaches by path */
    if (previous && xx_io_close(previous) != 0) return XXEMUL_STATUS_IO_ERROR;
    return XXEMUL_STATUS_OK;
}

static uint16_t floppy_transfer(xxemul *emulator, xx_io_device *image, int writing, uint32_t first, uint16_t count,
                                uint16_t segment, uint16_t offset)
{
    uint8_t bytes[FLOPPY_SECTOR_SIZE];
    int64_t disk = xx_io_total_size(image) / FLOPPY_SECTOR_SIZE;
    if (disk < 0 || !count || first >= (uint64_t)disk || count > (uint64_t)disk - first) return 0x0408u;
    if ((uint32_t)count * FLOPPY_SECTOR_SIZE > 0x10000u - offset) return 0x0908u;
    if (xx_io_seek64(image, (int64_t)first * FLOPPY_SECTOR_SIZE, SEEK_SET) != 0) return 0x200cu;
    for (uint16_t i = 0; i < count; ++i) {
        uint32_t address = xxemul_dos_linear(segment, (uint16_t)(offset + i * FLOPPY_SECTOR_SIZE));
        if (writing) {
            if (xxemul_read_memory(emulator, address, bytes, sizeof(bytes)) != XXEMUL_STATUS_OK ||
                xx_io_write(image, bytes, sizeof(bytes)) != sizeof(bytes)) return 0x200au;
        } else if (xx_io_read(image, bytes, sizeof(bytes)) != sizeof(bytes) ||
                   xxemul_write_memory(emulator, address, bytes, sizeof(bytes)) != XXEMUL_STATUS_OK) return 0x200bu;
    }
    return 0u;
}

static uint16_t absolute_transfer(xxemul *emulator, int writing)
{
    uint8_t drive = (uint8_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    uint16_t count = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    uint32_t first = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    uint16_t offset = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    uint16_t segment = emulator->x86.segment[XXEMUL_X86_DS];
    xx_io_device *image = drive < 2u ? emulator->dos_floppy[drive] : NULL;
    if (!image) return 0x8002u;
    if (count == 0xffffu) {
        uint8_t packet[10];
        if (xxemul_read_memory(emulator, xxemul_dos_linear(segment, offset), packet, sizeof(packet)) != XXEMUL_STATUS_OK)
            return 0x0408u;
        first = packet[0] | ((uint32_t)packet[1] << 8u) | ((uint32_t)packet[2] << 16u) | ((uint32_t)packet[3] << 24u);
        count = (uint16_t)(packet[4] | ((uint16_t)packet[5] << 8u));
        offset = (uint16_t)(packet[6] | ((uint16_t)packet[7] << 8u));
        segment = (uint16_t)(packet[8] | ((uint16_t)packet[9] << 8u));
    }
    return floppy_transfer(emulator, image, writing, first, count, segment, offset);
}

xxemul_status xxemul_dos_absolute_disk(xxemul *emulator, int writing)
{
    uint16_t error = absolute_transfer(emulator, writing);
    if (error) {
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, error);
        emulator->x86.flags |= UINT64_C(1);
    } else emulator->x86.flags &= ~UINT64_C(1);
    return XXEMUL_STATUS_OK;
}

uint16_t xxemul_dos_floppy_ioctl(xxemul *emulator, unsigned drive, uint16_t function)
{
    static const struct {
        uint16_t sectors, cylinders;
        uint8_t track, kind, clusters, roots, media, fat;
    } geometry[] = {{720, 40, 9, 0, 2, 112, 0xfd, 2}, {1440, 80, 9, 2, 2, 112, 0xf9, 3},
                    {2400, 80, 15, 1, 1, 224, 0xf9, 7}, {2880, 80, 18, 7, 1, 224, 0xf0, 9}};
    if (drive >= 2u || !emulator->dos_floppy[drive]) return 15u;
    xx_io_device *image = emulator->dos_floppy[drive];
    int64_t disk_sectors = xx_io_total_size(image) / FLOPPY_SECTOR_SIZE;
    size_t i = 0;
    while (i < sizeof(geometry) / sizeof(geometry[0]) && geometry[i].sectors != disk_sectors) ++i;
    if (i == sizeof(geometry) / sizeof(geometry[0])) return 21u;
    uint32_t addr = xxemul_dos_linear(emulator->x86.segment[XXEMUL_X86_DS], (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX]);
    uint8_t block[32] = {0};
    switch (function) {
        case 0x0860u:
            if (xxemul_read_memory(emulator, addr, block, 1u) != XXEMUL_STATUS_OK) return 87u;
            block[1] = geometry[i].kind;
            floppy_write_word(block + 4, geometry[i].cylinders);
            floppy_write_word(block + 7, FLOPPY_SECTOR_SIZE);
            block[9] = geometry[i].clusters;
            floppy_write_word(block + 10, 1u);
            block[12] = 2u;
            floppy_write_word(block + 13, geometry[i].roots);
            floppy_write_word(block + 15, geometry[i].sectors);
            block[17] = geometry[i].media;
            floppy_write_word(block + 18, geometry[i].fat);
            floppy_write_word(block + 20, geometry[i].track);
            floppy_write_word(block + 22, 2u);
            return xxemul_write_memory(emulator, addr, block, sizeof(block)) == XXEMUL_STATUS_OK ? 0u : 87u;
        case 0x0840u:
            if (xxemul_read_memory(emulator, addr, block, sizeof(block)) != XXEMUL_STATUS_OK) return 87u;
            /* Changing the geometry would reinterpret the bytes in the attached image. */
            if (floppy_read_word(block + 7) != FLOPPY_SECTOR_SIZE ||
                floppy_read_word(block + 15) != geometry[i].sectors ||
                floppy_read_word(block + 20) != geometry[i].track || floppy_read_word(block + 22) != 2u) return 87u;
            return 0u;
        case 0x0841u: case 0x0861u: {
            if (xxemul_read_memory(emulator, addr, block, 13u) != XXEMUL_STATUS_OK) return 87u;
            uint16_t head = floppy_read_word(block + 1), cylinder = floppy_read_word(block + 3);
            uint16_t sector = floppy_read_word(block + 5), count = floppy_read_word(block + 7);
            if (head >= 2u || cylinder >= geometry[i].cylinders || sector >= geometry[i].track ||
                count > geometry[i].track - sector) return 27u;
            uint16_t error = floppy_transfer(emulator, image, function == 0x0841u,
                                            (cylinder * 2u + head) * geometry[i].track + sector, count,
                                            floppy_read_word(block + 11), floppy_read_word(block + 9));
            return error ? (uint16_t)((error & 0xffu) + 19u) : 0u;
        }
        default: return 1u;
    }
}
