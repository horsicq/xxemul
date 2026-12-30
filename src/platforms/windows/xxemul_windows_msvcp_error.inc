/* MSVC errc values and messages are independent of the host errno. */
static xxemul_status win_msvcp_generic_message(xxemul_windows *process, uint64_t data,
                                               uint32_t error, uint64_t *result)
{
    static const struct { uint8_t code; char text[48]; } messages[] = {
        {0u, "success"}, {1u, "operation not permitted"}, {2u, "no such file or directory"},
        {3u, "no such process"}, {4u, "interrupted"}, {5u, "io error"}, {6u, "no such device or address"},
        {7u, "argument list too long"}, {8u, "executable format error"}, {9u, "bad file descriptor"},
        {10u, "no child process"}, {11u, "resource unavailable try again"}, {12u, "not enough memory"},
        {13u, "permission denied"}, {14u, "bad address"}, {16u, "device or resource busy"},
        {17u, "file exists"}, {18u, "cross device link"}, {19u, "no such device"}, {20u, "not a directory"},
        {21u, "is a directory"}, {22u, "invalid argument"}, {23u, "too many files open in system"},
        {24u, "too many files open"}, {25u, "inappropriate io control operation"}, {27u, "file too large"},
        {28u, "no space on device"}, {29u, "invalid seek"}, {30u, "read only file system"},
        {31u, "too many links"}, {32u, "broken pipe"}, {33u, "argument out of domain"},
        {34u, "result out of range"}, {36u, "resource deadlock would occur"}, {38u, "filename too long"},
        {39u, "no lock available"}, {40u, "function not supported"}, {41u, "directory not empty"},
        {42u, "illegal byte sequence"}, {100u, "address in use"}, {101u, "address not available"},
        {102u, "address family not supported"}, {103u, "connection already in progress"}, {104u, "bad message"},
        {105u, "operation canceled"}, {106u, "connection aborted"}, {107u, "connection refused"},
        {108u, "connection reset"}, {109u, "destination address required"}, {110u, "host unreachable"},
        {111u, "identifier removed"}, {112u, "operation in progress"}, {113u, "already connected"},
        {114u, "too many symbolic link levels"}, {115u, "message size"}, {116u, "network down"},
        {117u, "network reset"}, {118u, "network unreachable"}, {119u, "no buffer space"},
        {120u, "no message available"}, {121u, "no link"}, {122u, "no message"}, {123u, "no protocol option"},
        {124u, "no stream resources"}, {125u, "not a stream"}, {126u, "not connected"},
        {127u, "state not recoverable"}, {128u, "not a socket"}, {129u, "not supported"},
        {130u, "operation not supported"}, {132u, "value too large"}, {133u, "owner dead"},
        {134u, "protocol error"}, {135u, "protocol not supported"}, {136u, "wrong protocol type"},
        {137u, "stream timeout"}, {138u, "timed out"}, {139u, "text file busy"}, {140u, "operation would block"}
    };
    const size_t count = sizeof(messages) / sizeof(*messages);
    size_t index = 0u;
    while (index < count && messages[index].code != error) ++index;
    const char *text = index < count ? messages[index].text : "unknown error";
    /* Calls return independent, stable pointers into MSVCP's writable data. */
    *result = data + 0x1000u + index * sizeof(messages[0].text);
    return win_write(process, *result, text, strlen(text) + 1u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static unsigned win_msvcp_generic_error(uint32_t error)
{
    static const struct { uint16_t windows; uint8_t generic; } mapping[] = {
        {1u, 40u}, {2u, 2u}, {3u, 2u}, {4u, 24u}, {5u, 13u}, {6u, 22u}, {8u, 12u}, {12u, 13u},
        {14u, 12u}, {15u, 19u}, {16u, 13u}, {17u, 18u}, {19u, 13u}, {20u, 19u}, {21u, 11u},
        {25u, 5u}, {29u, 5u}, {30u, 5u}, {32u, 13u}, {33u, 39u}, {39u, 28u}, {50u, 129u},
        {53u, 2u}, {55u, 19u}, {67u, 2u}, {80u, 17u}, {82u, 13u}, {87u, 22u}, {109u, 32u},
        {110u, 5u}, {111u, 38u}, {112u, 28u}, {121u, 138u}, {123u, 2u}, {131u, 22u}, {142u, 16u},
        {145u, 41u}, {170u, 16u}, {183u, 17u}, {206u, 38u}, {212u, 39u}, {258u, 138u}, {267u, 22u},
        {995u, 105u}, {998u, 13u}, {1011u, 5u}, {1012u, 5u}, {1013u, 5u}, {1237u, 11u}, {1460u, 138u},
        {2401u, 16u}, {2404u, 16u}, {4393u, 22u}, {10004u, 4u}, {10009u, 9u}, {10013u, 13u},
        {10014u, 14u}, {10022u, 22u}, {10024u, 24u}, {10035u, 140u}, {10036u, 112u}, {10037u, 103u},
        {10038u, 128u}, {10039u, 109u}, {10040u, 115u}, {10041u, 136u}, {10042u, 123u}, {10043u, 135u},
        {10045u, 130u}, {10047u, 102u}, {10048u, 100u}, {10049u, 101u}, {10050u, 116u}, {10051u, 118u},
        {10052u, 117u}, {10053u, 106u}, {10054u, 108u}, {10055u, 119u}, {10056u, 113u}, {10057u, 126u},
        {10060u, 138u}, {10061u, 107u}, {10063u, 38u}, {10065u, 110u}
    };
    for (size_t i = 0u; i < sizeof(mapping) / sizeof(*mapping); ++i)
        if (mapping[i].windows == error) return mapping[i].generic;
    return 0u;
}
