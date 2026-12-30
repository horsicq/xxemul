/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static uint32_t dos_parts(xxemul_amigaos *p, unsigned lvo, uint32_t address, uint32_t file, uint32_t size)
{
    char path[DOS_PATH], part[DOS_PATH], result[DOS_PATH];
    const char *leaf;
    size_t n;
    if (!address || !guest_string(p, address, path, sizeof(path))) return 0;
    leaf = dos_leaf(path);
    if (lvo != 882) {
        if (lvo == 876 && leaf != path && leaf[-1] == '/') --leaf;
        return address + (uint32_t)(leaf - path);
    }
    if (!file || !guest_string(p, file, part, sizeof(part))) return 0;
    if (strchr(part, ':') && part[0] != ':') strcpy(result, part);
    else {
        const char *name = part;
        if (*name == ':') {
            char *colon = strchr(path, ':');
            if (colon) { colon[1] = 0; ++name; }
            else path[0] = 0;
        }
        n = strlen(path);
        if (snprintf(result, sizeof(result), "%s%s%s", path,
                     n && *name && path[n - 1] != ':' && path[n - 1] != '/' ? "/" : "", name) >= DOS_PATH)
            return dos_error(p, 120);
    }
    n = strlen(result) + 1u;
    if (n > size) return dos_error(p, 120);
    return write_guest(p, address, result, n) ? DOS_TRUE : 0;
}

static uint32_t dos_fault(xxemul_amigaos *p, unsigned lvo, uint32_t code, uint32_t header, uint32_t buffer, uint32_t length)
{
    static const struct { unsigned code; const char *text; } errors[] = {
        {103, "Not enough memory available"}, {105, "Task table full"}, {114, "Bad template"}, {115, "Bad number"},
        {116, "Required argument missing"}, {117, "Key needs an argument"}, {118, "Too many arguments"},
        {119, "Unmatched quotes"}, {120, "Line too long"}, {121, "File is not an object module"},
        {122, "Invalid resident library"}, {202, "Object in use"}, {203, "Object already exists"},
        {204, "Directory not found"}, {205, "Object not found"}, {206, "Invalid component name"}, {209, "Packet request type unknown"},
        {210, "Invalid stream component name"}, {211, "Invalid lock"}, {212, "Object is not of required type"},
        {213, "Disk not validated"}, {214, "Disk is write protected"}, {215, "Rename across devices"},
        {216, "Directory not empty"}, {217, "Too many levels"}, {218, "Device not mounted"}, {219, "Seek error"},
        {220, "Comment too big"}, {221, "Disk full"}, {222, "Delete protected"}, {223, "Write protected"},
        {224, "Read protected"}, {225, "Not a DOS disk"}, {226, "No disk in drive"}, {232, "No more entries in directory"},
        {233, "Object is soft link"}, {235, "Bad loadfile hunk"}, {236, "Function not implemented"}, {304, "Break"}
    };
    char prefix[DOS_PATH] = {0}, message[DOS_PATH + 96], fallback[48];
    const char *text = fallback;
    uint32_t result;
    size_t n;
    if (header && !guest_string(p, header, prefix, sizeof(prefix))) return 0;
    snprintf(fallback, sizeof(fallback), "Error code %" PRId32, (int32_t)code);
    for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); ++i)
        if (code == errors[i].code) { text = errors[i].text; break; }
    n = code ? (size_t)snprintf(message, sizeof(message), "%s%s%s", prefix, header ? ": " : "", text) : 0;
    if (lvo == 474) {
        if (n) message[n++] = '\n';
        result = write_bytes(p, dos_stream(p, 1), message, n) == UINT32_MAX ? 0 : DOS_TRUE;
    } else {
        if (!buffer || !length) return dos_error(p, code);
        if (n >= length) n = length - 1u;
        message[n] = 0;
        result = write_guest(p, buffer, message, n + 1) ? (uint32_t)n : 0;
    }
    p->ioerr = code;
    return result;
}

/* VFWritef uses BCPL fields and longword arguments. VFPrintf uses the
 * distinct RawDoFmt grammar and word-sized numbers. */
static uint32_t dos_writef(xxemul_amigaos *p, uint32_t fh, uint32_t format, uint32_t arguments)
{
    char fmt[4096], value[4096];
    text_buffer out = {0};
    uint32_t result = UINT32_MAX;
    if (!format || !guest_string(p, format, fmt, sizeof(fmt))) return result;
    for (size_t i = 0; fmt[i]; ++i) {
        unsigned width = 0;
        uint32_t arg;
        int code;
        size_t n;
        if (fmt[i] != '%' || fmt[i + 1] == '%') {
            if (!append(&out, fmt + i, 1)) goto done;
            if (fmt[i] == '%') ++i;
            continue;
        }
        code = toupper((unsigned char)fmt[++i]);
        if (!code) break;
        arg = get_number(p, arguments, 4);
        arguments += 4;
        if (code == '$') continue;
        if (strchr("TOXIU", code) && fmt[i + 1]) {
            int w = toupper((unsigned char)fmt[++i]);
            width = isdigit(w) ? (unsigned)(w - '0') : isalpha(w) ? (unsigned)(w - 'A' + 10) : 0;
        }
        if (code == 'S' || code == 'T') {
            if (!guest_string(p, arg, value, sizeof(value))) goto done;
            n = strlen(value);
        } else if (code == 'C') {
            value[0] = (char)arg;
            n = 1;
        } else {
            if (code == 'O') n = (size_t)snprintf(value, sizeof(value), "%0*" PRIo32, (int)width, arg);
            else if (code == 'X') n = (size_t)snprintf(value, sizeof(value), "%0*" PRIX32, (int)width, arg);
            else if (code == 'U') n = (size_t)snprintf(value, sizeof(value), "%*" PRIu32, (int)width, arg);
            else n = (size_t)snprintf(value, sizeof(value), "%*" PRId32, (int)width, (int32_t)arg);
            if (width && n > width) { memmove(value, value + n - width, width); n = width; }
        }
        if (!append(&out, value, n)) goto done;
        while (n++ < width)
            if (!append(&out, " ", 1)) goto done;
    }
    result = write_bytes(p, fh, out.data ? out.data : "", out.size);
done:
    free(out.data);
    return result;
}

static uint32_t dos_buffered(xxemul_amigaos *p, unsigned lvo, uint32_t fh, uint32_t buffer, uint32_t size, uint32_t count)
{
    const int i = file_index(p, fh);
    uint32_t n = 0;
    if (i < 0) { p->ioerr = 209; return lvo == 216 || lvo == 336 || lvo == 360 ? 0 : UINT32_MAX; }
    switch (lvo) {
        case 216: return p->comm[i] || p->console[i] == 1 || p->console[i] == 2 ? DOS_TRUE : 0;
        case 306: return transfer(p, fh, 0x19900u, 1, 0) == 1 ? get_number(p, 0x19900u, 1) : UINT32_MAX;
        case 324: case 330:
            if (!size || !count) return 0;
            if (count > INT32_MAX / size) { p->ioerr = 115; return UINT32_MAX; }
            n = transfer(p, fh, buffer, size * count, lvo == 330);
            return n == UINT32_MAX ? n : n / size;
        case 336:
            if (!buffer || !size) return 0;
            while (n + 1 < size && transfer(p, fh, buffer + n, 1, 0) == 1)
                if (get_number(p, buffer + n++, 1) == '\n') break;
            store_byte(p, buffer + n, 0);
            return n ? buffer : 0;
        case 348: return dos_writef(p, fh, buffer, size);
        case 360:
            if (p->files[i] && fflush(p->files[i])) return dos_error(p, 221);
            p->ioerr = 0;
            return DOS_TRUE;
        default: return dos_error(p, 209);
    }
}
