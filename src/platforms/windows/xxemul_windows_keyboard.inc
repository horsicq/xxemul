/* US keyboard. The array index is the set 1 scan code. Extended keys
   share their low byte with a key on the main keyboard or keypad. */
static uint32_t win_map_virtual_key(uint32_t code, uint32_t mode)
{
    static const uint8_t keys[] = {
        0, 0x1b, '1','2','3','4','5','6','7','8','9','0',0xbd,0xbb,0x08,0x09,
        'Q','W','E','R','T','Y','U','I','O','P',0xdb,0xdd,0x0d,0xa2,'A','S',
        'D','F','G','H','J','K','L',0xba,0xde,0xc0,0xa0,0xdc,'Z','X','C','V',
        'B','N','M',0xbc,0xbe,0xbf,0xa1,0x6a,0xa4,0x20,0x14,0x70,0x71,0x72,0x73,0x74,
        0x75,0x76,0x77,0x78,0x79,0x90,0x91,0x24,0x26,0x21,0x6d,0x25,0x0c,0x27,0x6b,0x23,
        0x28,0x22,0x2d,0x2e,0,0,0xe2,0x7a,0x7b
    };
    static const struct { uint8_t scan, key; } extended[] = {
        {0x1c,0x0d}, {0x1d,0xa3}, {0x35,0x6f}, {0x37,0x2c}, {0x38,0xa5},
        {0x47,0x24}, {0x48,0x26}, {0x49,0x21}, {0x4b,0x25}, {0x4d,0x27},
        {0x4f,0x23}, {0x50,0x28}, {0x51,0x22}, {0x52,0x2d}, {0x53,0x2e},
        {0x5b,0x5b}, {0x5c,0x5c}, {0x5d,0x5d}
    };
    static const uint8_t numpad[] = {0x52,0x4f,0x50,0x51,0x4b,0x4c,0x4d,0x47,0x48,0x49,0x37,0x4e,0,0x4a,0x53,0x35};
    size_t i;
    if (!code) return 0u;
    if (mode == 2u) { /* MAPVK_VK_TO_CHAR */
        if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') ||
            code == 8u || code == 9u || code == 13u || code == 27u || code == 32u) return code;
        if (code >= 0x60u && code <= 0x6fu) return (uint8_t)"0123456789*+,-./"[code - 0x60u];
        if (code >= 0xbau && code <= 0xc0u) return (uint8_t)";=,-./\x60"[code - 0xbau];
        if (code >= 0xdbu && code <= 0xdeu) return (uint8_t)"[\\]'"[code - 0xdbu];
        if (code == 0xe2u) return '\\';
    } else if (mode == 0u || mode == 4u) {
        if (code >= 0x10u && code <= 0x12u) code = 0xa0u + (code - 0x10u) * 2u;
        if (code >= 0x60u && code <= 0x6eu) return numpad[code - 0x60u];
        if (code == 0x13u) return 0x45u;
        if (code != 0x0du) {
            for (i = 0u; i < sizeof(extended) / sizeof(*extended); ++i)
                if (extended[i].key == code) return extended[i].scan | (mode == 4u ? 0xe000u : 0u);
        }
        for (i = 0u; i < sizeof(keys); ++i) if (keys[i] == code) return (uint32_t)i;
    } else if (mode == 1u || mode == 3u) {
        uint32_t key = 0u;
        if (code < sizeof(keys)) key = keys[code];
        else if ((code >> 8u) == 0xe0u) {
            for (i = 0u; i < sizeof(extended) / sizeof(*extended); ++i)
                if (extended[i].scan == (uint8_t)code) key = extended[i].key;
        }
        if (mode == 1u && key >= 0xa0u && key <= 0xa5u) key = 0x10u + (key - 0xa0u) / 2u;
        return key;
    }
    return 0u;
}
