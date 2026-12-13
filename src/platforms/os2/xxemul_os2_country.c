/* SPDX-License-Identifier: MIT */
#include "xxemul_os2_country.h"

#include <string.h>

static int range(size_t size, size_t offset, size_t length)
{
    return offset <= size && length <= size - offset;
}

static uint16_t u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8u);
}

static uint32_t u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8u | (uint32_t)p[2] << 16u | (uint32_t)p[3] << 24u;
}

void xxemul_os2_country_virtual_cp437(uint8_t map[256])
{
    static const uint8_t pairs[][2] = {
        {0x81, 0x9a}, {0x82, 0x90}, {0x84, 0x8e}, {0x86, 0x8f}, {0x87, 0x80},
        {0x91, 0x92}, {0x94, 0x99}, {0xa4, 0xa5}, {0xe5, 0xe4}, {0xed, 0xe8}
    };
    if (!map) return;
    for (unsigned i = 0; i < 256; ++i) map[i] = (uint8_t)i;
    for (unsigned i = 'a'; i <= 'z'; ++i) map[i] = (uint8_t)(i - ('a' - 'A'));
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) map[pairs[i][0]] = pairs[i][1];
}

int xxemul_os2_country_upper_map(const uint8_t *bytes, size_t size, uint16_t country,
                                 uint16_t codepage, uint8_t map[256])
{
    static const uint8_t header[] = {0xff, 'C', 'O', 'U', 'N', 'T', 'R', 'Y'};
    static const uint8_t ucase[] = {0xff, 'U', 'C', 'A', 'S', 'E', ' ', ' '};
    uint8_t result[256];
    size_t cursor;
    uint16_t count;
    if (!bytes || !map || !country || !codepage || !range(size, 0, 0x17u) || memcmp(bytes, header, sizeof(header))) return 0;
    cursor = u32(bytes + 0x13u);
    if (!range(size, cursor, 2)) return 0;
    count = u16(bytes + cursor);
    cursor += 2;
    for (uint32_t entry = 0; entry < count; ++entry) {
        uint16_t length;
        size_t sub;
        if (!range(size, cursor, 2)) return 0;
        length = u16(bytes + cursor);
        if (length < 12 || !range(size, cursor + 2, length)) return 0;
        if (u16(bytes + cursor + 2) != country || u16(bytes + cursor + 4) != codepage) {
            cursor += 2u + length;
            continue;
        }
        sub = u32(bytes + cursor + 10);
        if (!range(size, sub, 2)) return 0;
        uint16_t sub_count = u16(bytes + sub);
        sub += 2;
        for (uint32_t item = 0; item < sub_count; ++item) {
            uint16_t sub_length;
            size_t data;
            if (!range(size, sub, 2)) return 0;
            sub_length = u16(bytes + sub);
            if (sub_length < 6 || !range(size, sub + 2, sub_length)) return 0;
            if (u16(bytes + sub + 2) != 2u) {
                sub += 2u + sub_length;
                continue;
            }
            data = u32(bytes + sub + 4);
            if (!range(size, data, 10u + 128u) || memcmp(bytes + data, ucase, sizeof(ucase)) || u16(bytes + data + 8) != 128u) return 0;
            for (unsigned i = 0; i < 128; ++i) result[i] = (uint8_t)(i >= 'a' && i <= 'z' ? i - ('a' - 'A') : i);
            memcpy(result + 128, bytes + data + 10, 128);
            memcpy(map, result, sizeof(result));
            return 1;
        }
        return 0;
    }
    return 0;
}
