/* SPDX-License-Identifier: MIT */

/* The ntdll functions that turn a DOS path into a native one, and the small
 * calls that programs make with the result. */

static uint32_t win_rtl_dos_error(uint32_t status)
{
    static const uint32_t codes[][2] = {
        {0x00000000u, 0u}, {0x00000103u, 997u}, {0x80000005u, 234u}, {0x80000006u, 18u},
        {0xc0000001u, 31u}, {0xc0000002u, 1u}, {0xc0000003u, 87u}, {0xc0000004u, 24u},
        {0xc0000005u, 998u}, {0xc0000008u, 6u}, {0xc000000du, 87u}, {0xc000000eu, 433u},
        {0xc000000fu, 2u}, {0xc0000010u, 1u}, {0xc0000011u, 38u}, {0xc0000017u, 8u},
        {0xc0000018u, 487u}, {0xc000001du, 3221225501u}, {0xc0000022u, 5u}, {0xc0000023u, 122u},
        {0xc0000024u, 6u}, {0xc0000033u, 123u}, {0xc0000034u, 2u}, {0xc0000035u, 183u},
        {0xc000003au, 3u}, {0xc000003bu, 161u}, {0xc0000043u, 32u}, {0xc0000054u, 33u},
        {0xc0000056u, 5u}, {0xc0000061u, 1314u}, {0xc000007au, 127u}, {0xc000007bu, 193u},
        {0xc000007cu, 1008u}, {0xc000007fu, 112u}, {0xc0000095u, 534u}, {0xc000009au, 1450u},
        {0xc00000b1u, 232u}, {0xc00000bau, 5u}, {0xc00000bbu, 50u}, {0xc00000d4u, 17u},
        {0xc00000fdu, 1001u}, {0xc0000101u, 145u}, {0xc0000103u, 267u}, {0xc0000106u, 206u},
        {0xc0000121u, 5u}, {0xc0000135u, 126u}, {0xc0000139u, 127u}, {0xc000014bu, 109u},
        {0xc0000225u, 1168u}
    };
    for (size_t i = 0u; i < sizeof(codes) / sizeof(*codes); ++i)
        if (codes[i][0] == status) return codes[i][1];
    return 317u; /* ERROR_MR_MID_NOT_FOUND */
}

/* Writes a UNICODE_STRING with a text of its own, which ends with a zero. */
static uint32_t win_rtl_unicode_new(xxemul_windows *process, uint64_t descriptor, const uint16_t *text, size_t length, uint64_t *address)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t bytes[2];
    if (length > 32766u) return UINT32_C(0xc0000106);
    *address = win_heap_alloc(process, (uint64_t)(length + 1u) * 2u);
    if (!*address) return UINT32_C(0xc0000017);
    for (size_t i = 0u; i <= length; ++i) {
        const uint16_t unit = i < length ? text[i] : 0u;
        bytes[0] = (uint8_t)unit;
        bytes[1] = (uint8_t)(unit >> 8u);
        if (!win_write(process, *address + i * 2u, bytes, 2u)) return UINT32_C(0xc0000005);
    }
    return win_store(process, descriptor, 2u, length * 2u) && win_store(process, descriptor + 2u, 2u, (length + 1u) * 2u) &&
           win_store(process, descriptor + width, width, *address) ? 0u : UINT32_C(0xc0000005);
}

/* Returns the length of the native path, 0 when the path has no meaning. */
static size_t win_rtl_native_path(xxemul_windows *process, const uint16_t *input, size_t count, uint16_t *output, size_t *part)
{
    static const char device[] = "\\??\\", share[] = "UNC\\";
    uint16_t full[WIN_FULL_PATH_CAPACITY];
    size_t length, skip = 0u, used = 4u, name = 0u;
    char guest[16];
    *part = 0u;
    for (size_t i = 0u; i < 4u; ++i) output[i] = (uint8_t)device[i];
    if (count >= 4u && input[0] == '\\' && (input[1] == '\\' || input[1] == '?') && input[2] == '?' && input[3] == '\\') {
        /* Already a path that Windows takes as it is. */
        memcpy(full, input, count * sizeof(*full));
        length = count;
        skip = 4u;
        for (name = length; name > 4u && full[name - 1u] != '\\'; --name) { }
        if (name == length) name = 0u;
    } else {
        for (length = 0u; length < count && length + 1u < sizeof(guest) && input[length] < 0x80u; ++length) guest[length] = (char)input[length];
        guest[length] = 0;
        if (length == count && win_guest_device(guest, NULL, NULL) && !strpbrk(guest, "\\/:.")) {
            for (size_t i = 0u; i < count; ++i) output[used++] = input[i];
            return used;
        }
        length = win_full_path_normalize(process->guest_directory, input, count, full, &name);
        if (!length) return 0u;
        if (length >= 4u && full[0] == '\\' && full[1] == '\\' && (full[2] == '.' || full[2] == '?') && full[3] == '\\') skip = 4u;
        else if (length >= 2u && full[0] == '\\' && full[1] == '\\') {
            for (size_t i = 0u; i < 4u; ++i) output[used++] = (uint8_t)share[i];
            skip = 2u;
        }
    }
    if (used + length - skip >= WIN_FULL_PATH_CAPACITY) return 0u;
    if (name) *part = used + name - skip;
    memcpy(output + used, full + skip, (length - skip) * sizeof(*output));
    return used + length - skip;
}

/* RtlDosPathNameToNtPathName_U and its variants. */
static xxemul_status win_rtl_dos_path(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const int with_status = win_suffix(name, "_WithStatus");
    uint16_t *input = (uint16_t *)malloc(2u * WIN_FULL_PATH_CAPACITY * sizeof(*input));
    uint32_t status = 0u;
    size_t count = 0u, length = 0u, part = 0u;
    uint64_t unit, address = 0u;
    if (!input) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (; arg[0]; ++count) {
        if (count == WIN_FULL_PATH_CAPACITY) { status = UINT32_C(0xc0000106); break; }
        if (!win_load(process, arg[0] + count * 2u, 2u, &unit)) { status = UINT32_C(0xc0000005); break; }
        if (!unit) break;
        input[count] = (uint16_t)unit;
    }
    if (!status) {
        if (count) length = win_rtl_native_path(process, input, count, input + WIN_FULL_PATH_CAPACITY, &part);
        status = length ? win_rtl_unicode_new(process, arg[1], input + WIN_FULL_PATH_CAPACITY, length, &address) : UINT32_C(0xc0000033);
    }
    free(input);
    if (!status && arg[2] && !win_store(process, arg[2], width, part ? address + part * 2u : 0u)) status = UINT32_C(0xc0000005);
    /* The path is always complete: there is no name relative to a directory handle. */
    for (unsigned i = 0u; !status && arg[3] && i < 4u; ++i)
        if (!win_store(process, arg[3] + i * width, width, 0u)) status = UINT32_C(0xc0000005);
    *result = with_status ? status : !status;
    return XXEMUL_STATUS_OK;
}

static int win_rtl_text_names(const char *name)
{
    return win_equal(name, "RtlUnicodeToOemN") || win_equal(name, "RtlUnicodeToMultiByteN") || win_equal(name, "RtlOemToUnicodeN") ||
           win_equal(name, "RtlMultiByteToUnicodeN") || win_equal(name, "RtlUnicodeToMultiByteSize") || win_equal(name, "RtlMultiByteToUnicodeSize");
}

/* (destination, bytes, *written, source, bytes) and (*bytes, source, bytes).
 * Text that does not fit is cut. Only the OEM functions report it. */
static xxemul_status win_rtl_text(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    const int oem = strstr(name, "Oem") != NULL, narrow = win_prefix(name, "RtlUnicode"), size_only = win_suffix(name, "Size");
    /* RtlUnicodeToOemN of Windows 11 24H2 writes the ANSI code page. */
    const int oem_page = oem && (!narrow || win_version(process)->build < 26100u);
    const uint64_t source = arg[size_only ? 1 : 3];
    const size_t from = narrow ? 2u : 1u, to = narrow ? 1u : 2u;
    size_t units = (size_t)(uint32_t)arg[size_only ? 2 : 4] / from, room = (size_t)(uint32_t)arg[1] / to;
    uint8_t *input;
    int cut = 0;
    *result = 0u;
    if (size_only) return win_store(process, arg[0], 4u, units * to) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    if (units > room) {
        cut = 1;
        units = room;
    }
    if (units > WIN_MAX_IO / 4u) return XXEMUL_STATUS_LIMIT_REACHED;
    input = (uint8_t *)malloc(units * 2u + 1u);
    if (!input) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (units && !win_read(process, source, input, units * from)) {
        free(input);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    for (size_t step = 0u; step < units; ++step) {
        const size_t i = narrow ? step : units - 1u - step; /* in place */
        int substituted = 0;
        if (narrow) {
            const uint16_t unit = win_le16(input + 2u * i);
            uint8_t byte = oem_page ? win_cp437_byte(unit, '?', &substituted) : win_cp1252_byte(unit, '?', &substituted);
            if (substituted && !oem_page) (void)win_cp1252_best_fit(unit, &byte);
            input[i] = byte;
        } else {
            const uint8_t byte = input[i];
            win_put16(input + 2u * i, oem_page ? win_cp437_unit(byte) : byte >= 0x80u && byte < 0xa0u ? win_cp1252_upper[byte - 0x80u] : byte);
        }
    }
    if ((units && !win_write(process, arg[0], input, units * to)) || (arg[2] && !win_store(process, arg[2], 4u, units * to))) {
        free(input);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    free(input);
    if (cut && oem) *result = UINT32_C(0x80000005);
    return XXEMUL_STATUS_OK;
}

static int win_rtl_path_names(const char *name)
{
    return win_rtl_text_names(name) || win_equal(name, "RtlSetLastWin32ErrorAndNtStatusFromNtStatus") || win_prefix(name, "RtlDosPathNameTo") || win_equal(name, "RtlReleaseRelativeName") || win_equal(name, "RtlFreeUnicodeString") ||
           win_equal(name, "RtlCreateUnicodeStringFromAsciiz") || win_prefix(name, "RtlNtStatusToDosError") ||
           win_equal(name, "RtlDisownModuleHeapAllocation") || win_equal(name, "RtlFindLeastSignificantBit") ||
           win_equal(name, "NtSetInformationFile") || win_equal(name, "NtQueryVolumeInformationFile");
}

static xxemul_status win_rtl_path_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint32_t last_error = process->last_error;
    xxemul_status call = XXEMUL_STATUS_OK;
    xxemul_windows_unicode_value text;
    uint64_t value = 0u;
    uint32_t status;

    if (win_equal(name, "RtlSetLastWin32ErrorAndNtStatusFromNtStatus")) {
        *result = process->last_error = win_rtl_dos_error((uint32_t)arg[0]);
        return XXEMUL_STATUS_OK;
    }
    if (win_rtl_text_names(name)) return win_rtl_text(process, name, arg, result);
    if (win_prefix(name, "RtlDosPathNameTo")) return win_rtl_dos_path(process, name, arg, result);
    if (win_equal(name, "RtlReleaseRelativeName")) return XXEMUL_STATUS_OK;
    if (win_equal(name, "RtlDisownModuleHeapAllocation")) { *result = 0u; return XXEMUL_STATUS_OK; }
    if (win_prefix(name, "RtlNtStatusToDosError")) { *result = win_rtl_dos_error((uint32_t)arg[0]); return XXEMUL_STATUS_OK; }
    if (win_equal(name, "RtlFindLeastSignificantBit")) {
        uint64_t bits = width == 8u ? arg[0] : (arg[0] & UINT32_MAX) | arg[1] << 32u;
        *result = 0u;
        if (!bits) { *result = UINT64_C(0xff); return XXEMUL_STATUS_OK; }
        for (; !(bits & 1u); bits >>= 1u) ++*result;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "RtlFreeUnicodeString")) {
        if (!arg[0]) return XXEMUL_STATUS_OK;
        if (!win_process_unicode(process, arg[0], &text)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_allocation *allocation = text.address ? win_find_allocation(process, text.address) : NULL;
        if (allocation) win_allocation_release(process, allocation);
        return win_store(process, arg[0], 4u, 0u) && win_store(process, arg[0] + width, width, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (win_equal(name, "RtlCreateUnicodeStringFromAsciiz")) {
        size_t count = 0u;
        uint16_t *units = (uint16_t *)malloc(WIN_FULL_PATH_CAPACITY * sizeof(*units));
        if (!units) return XXEMUL_STATUS_OUT_OF_MEMORY;
        for (; count < WIN_FULL_PATH_CAPACITY; ++count) {
            if (!win_load(process, arg[1] + count, 1u, &value)) { free(units); return XXEMUL_STATUS_ADDRESS_FAULT; }
            if (!value) break;
            units[count] = win_reg_ansi((uint8_t)value);
        }
        *result = !win_rtl_unicode_new(process, arg[0], units, count, &value);
        free(units);
        return XXEMUL_STATUS_OK;
    }

    win_api api = {0};
    (void)win_copy(api.module, sizeof(api.module), "kernel32.dll");
    process->last_error = 0u;
    if (win_equal(name, "NtSetInformationFile")) {
        if ((uint32_t)arg[4] != 13u) {
            status = UINT32_C(0xc0000002); /* only FileDispositionInformation */
        } else if ((uint32_t)arg[3] < 1u) {
            status = UINT32_C(0xc0000004);
        } else {
            const uint64_t args[4] = {arg[0], 4u, arg[2], arg[3]};
            uint64_t padded[12] = {0};
            memcpy(padded, args, sizeof(args));
            (void)win_copy(api.name, sizeof(api.name), "SetFileInformationByHandle");
            call = win_call(process, &api, padded, &value);
            status = value ? 0u : win_nt_status(process->last_error);
        }
    } else if ((uint32_t)arg[4] != 4u) {
        status = UINT32_C(0xc0000002); /* only FileFsDeviceInformation */
    } else if ((uint32_t)arg[3] < 8u) {
        status = UINT32_C(0xc0000004);
    } else {
        uint64_t args[12] = {arg[0]};
        (void)win_copy(api.name, sizeof(api.name), "GetFileType");
        call = win_call(process, &api, args, &value);
        /* A disk, a pipe, the console or the null device. */
        const uint32_t type = value == 1u ? 7u : value == 3u ? 0x11u : win_console_input_at(process, arg[0]) || win_console_screen_at(process, arg[0]) ? 0x50u : 0x15u;
        status = !value ? UINT32_C(0xc0000008) : win_store(process, arg[2], 4u, type) && win_store(process, arg[2] + 4u, 4u, 0x20u) ? 0u : UINT32_C(0xc0000005);
    }
    process->last_error = last_error;
    if (status != UINT32_C(0xc0000002) && status != UINT32_C(0xc0000004) && status != UINT32_C(0xc0000008))
        status = win_nt_store_io_status(process, arg[1], status, !status && !win_equal(name, "NtSetInformationFile") ? 8u : 0u);
    *result = status;
    return call;
}
