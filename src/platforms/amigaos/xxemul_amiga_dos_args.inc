/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* LocalVar nodes are accessible through pr_LocalVars and FindVar. Global
 * variables use a separate list shared by the simulated processes. */
#define DOS_GLOBALS 0x198c0u
#define DOS_ARG_MAX 100u
#define DOS_WORD_MAX 256u

static uint32_t dos_find_var(xxemul_amigaos *p, uint32_t list, const char *name, uint8_t type)
{
    char key[DOS_PATH];
    uint32_t var = get_number(p, list, 4);
    while (var && var != list + 4 && !p->terminal) {
        if (get_number(p, var + 8, 1) == type && guest_string(p, var + 24, key, sizeof(key)) && dos_equal(key, name, DOS_PATH)) return var;
        var = get_number(p, var, 4);
    }
    return 0;
}

static uint32_t dos_add_var(xxemul_amigaos *p, uint32_t list, const char *name, uint8_t type, uint32_t source, uint32_t length)
{
    const uint32_t n = (uint32_t)strlen(name) + 1;
    uint32_t var;
    if (length > TEXT_LIMIT || (uint64_t)source + length > p->e->region_size) return dos_error(p, 120);
    var = allocate(p, 24 + n + length + 1, 0x10001u);
    if (!var) return dos_error(p, 103);
    store_byte(p, var + 8, type);
    store_number(p, var + 10, var + 24);
    store_number(p, var + 16, var + 24 + n);
    store_number(p, var + 20, length);
    write_guest(p, var + 24, name, n);
    if (length) write_guest(p, var + 24 + n, p->e->region_data + source, length);
    exec_add_tail(p, list, var);
    return var;
}

static void dos_copy_vars(xxemul_amigaos *p, uint32_t process)
{
    const uint32_t list = exec_task(p) + 208;
    uint32_t var = get_number(p, list, 4);
    while (var && var != list + 4 && !p->terminal) {
        char name[DOS_PATH];
        if (!guest_string(p, var + 24, name, sizeof(name))) return;
        dos_add_var(p, process + 208, name, (uint8_t)get_number(p, var + 8, 1), get_number(p, var + 16, 4), get_number(p, var + 20, 4));
        var = get_number(p, var, 4);
    }
}

static void dos_free_vars(xxemul_amigaos *p, uint32_t process)
{
    uint32_t var;
    while ((var = exec_rem_head(p, process + 208)) && !p->terminal) release(p, var);
}

static uint32_t dos_variable(xxemul_amigaos *p, unsigned lvo, uint32_t name, uint32_t buffer, uint32_t size, uint32_t flags)
{
    char key[DOS_PATH];
    const uint32_t local = exec_task(p) + 208;
    uint32_t list, var;
    if (lvo == 912 || lvo == 918) flags = buffer;
    list = (flags & 0x100u) && lvo != 918 ? DOS_GLOBALS : local;
    p->ioerr = 0;
    if (!name || !guest_string(p, name, key, sizeof(key)) || !key[0]) return dos_error(p, 205);
    var = dos_find_var(p, list, key, (uint8_t)flags);
    if (!var && !(flags & 0x300u) && (lvo == 906 || lvo == 912)) var = dos_find_var(p, DOS_GLOBALS, key, (uint8_t)flags);
    if (lvo == 918) return var; /* FindVar */
    if (lvo == 906) { /* GetVar */
        const int terminate = (flags & 0xc00u) != 0xc00u;
        uint32_t value, length;
        if (!var || !buffer || !size) {
            p->ioerr = size ? 205 : 115;
            return UINT32_MAX;
        }
        value = get_number(p, var + 16, 4);
        length = p->ioerr = get_number(p, var + 20, 4);
        if (length > size - terminate) length = size - terminate;
        if ((uint64_t)value + length > p->e->region_size) return UINT32_MAX;
        if (!(flags & 0x400u)) {
            const uint8_t *end = memchr(p->e->region_data + value, '\n', length);
            if (end) length = (uint32_t)(end - (p->e->region_data + value));
        }
        if (!write_guest(p, buffer, p->e->region_data + value, length)) return UINT32_MAX;
        if (terminate) store_byte(p, buffer + length, 0);
        return length;
    }
    if (lvo == 900 && buffer) { /* SetVar */
        if (size == UINT32_MAX) {
            const uint8_t *end = buffer < p->e->region_size ? memchr(p->e->region_data + buffer, 0, p->e->region_size - buffer) : NULL;
            if (!end) return dos_error(p, 120);
            size = (uint32_t)(end - (p->e->region_data + buffer));
        }
        if (!dos_add_var(p, list, key, (uint8_t)flags, buffer, size)) return 0;
    } else if (!var) return dos_error(p, 205);
    if (var) {
        exec_remove(p, var);
        release(p, var);
    }
    return DOS_TRUE;
}

typedef struct dos_option {
    char *name, *modifiers;
    uint32_t value;
    unsigned count;
} dos_option;

static int dos_keyword(const dos_option *option, const char *word, size_t length)
{
    const char *name = option->name;
    while (*name) {
        const size_t n = strcspn(name, "=");
        if (length == n && dos_equal(name, word, n)) return 1;
        name += n;
        if (*name) ++name;
    }
    return 0;
}

static uint32_t dos_argument_value(xxemul_amigaos *p, const dos_option *opt, const char *word, uint32_t *buffer)
{
    const uint32_t value = *buffer;
    if (strchr(opt->modifiers, 'N')) {
        char *end;
        long number;
        errno = 0;
        number = strtol(word, &end, 10);
        if (!*word || *end || errno == ERANGE || number < INT32_MIN || number > INT32_MAX) return dos_error(p, 115);
        store_number(p, value, (uint32_t)number);
        *buffer += 4;
    } else {
        const uint32_t n = (uint32_t)strlen(word) + 1;
        write_guest(p, value, word, n);
        *buffer += (n + 3u) & ~3u;
    }
    return value;
}

/* Return one RDArgs allocation containing converted numbers, strings and
 * the optional /M pointer array. A supplied RDArgs remains caller-owned. */
static uint32_t dos_read_args(xxemul_amigaos *p, uint32_t format, uint32_t array, uint32_t supplied)
{
    dos_option options[DOS_ARG_MAX] = {{0}};
    char spec[2048], line[4096], words[4096], *next, *out = words;
    const char *input, *items[DOS_WORD_MAX], *starts[DOS_WORD_MAX];
    unsigned count = 0, used = 0, positional = 0, multi = DOS_ARG_MAX, multiples = 0;
    uint32_t source, needed, memory = 0, result, buffer, vector = 0;
    const uint32_t flags = supplied ? get_number(p, supplied + 28, 4) : 0;
    p->ioerr = 0;
    if (!format || !array || !guest_string(p, format, spec, sizeof(spec))) return dos_error(p, 114);
    next = spec;
    while (*next) {
        dos_option *opt;
        char *comma, *slash;
        if (count == DOS_ARG_MAX) return dos_error(p, 114);
        opt = &options[count];
        comma = strchr(next, ',');
        if (comma) *comma++ = 0;
        opt->name = next;
        slash = strchr(next, '/');
        if (slash) {
            *slash++ = 0;
            opt->modifiers = slash;
            for (; *slash; ++slash) {
                *slash = (char)toupper((unsigned char)*slash);
                if (!strchr("/AKMNSTF", *slash)) return dos_error(p, 114);
            }
        } else opt->modifiers = next + strlen(next);
        if (!*opt->name) return dos_error(p, 114);
        if (strchr(opt->modifiers, 'M')) {
            if (multi != DOS_ARG_MAX) return dos_error(p, 114);
            multi = count;
        }
        opt->value = get_number(p, array + 4 * count, 4);
        ++count;
        if (!comma) break;
        next = comma;
    }
    source = supplied ? get_number(p, supplied, 4) : 0;
    if (source) {
        const uint32_t length = get_number(p, supplied + 4, 4), index = get_number(p, supplied + 8, 4);
        if (index > length || length - index >= sizeof(line) || !read_guest(p, source + index, line, length - index)) return dos_error(p, 120);
        line[length - index] = 0;
        store_number(p, supplied + 8, index + (uint32_t)strcspn(line, "\n") + (strchr(line, '\n') != NULL));
    } else if (flags & 1u) { /* RDAF_STDIN */
        const uint32_t input_handle = get_number(p, exec_task(p) + 156, 4);
        size_t n = 0;
        while (n + 1 < sizeof(line) && transfer(p, input_handle, 0x19900u, 1, 0) == 1) {
            line[n++] = (char)get_number(p, 0x19900u, 1);
            if (line[n - 1] == '\n') break;
        }
        line[n] = 0;
        if (p->waiting) return 0;
    } else {
        source = get_number(p, exec_task(p) + 204, 4);
        if (!source || !guest_string(p, source, line, sizeof(line))) return dos_error(p, 120);
    }
    line[strcspn(line, "\r\n")] = 0;
    input = line;
    while (*input) {
        int quoted = 0;
        while (*input == ' ' || *input == '\t') ++input;
        if (!*input || *input == ';') break;
        if (used == DOS_WORD_MAX) return dos_error(p, 118);
        starts[used] = input;
        items[used++] = out;
        while (*input && (quoted || (*input != ' ' && *input != '\t'))) {
            char c = *input++;
            if (c == '"') { quoted = !quoted; continue; }
            if (c == '*' && *input) {
                c = *input++;
                if (c == 'N' || c == 'n') c = '\n';
                else if (c == 'E' || c == 'e') c = 27;
            }
            *out++ = c;
        }
        if (quoted) return dos_error(p, 119);
        *out++ = 0;
    }
    needed = (uint32_t)strlen(line) + (multi == DOS_ARG_MAX ? 4 : 12) * used + 8;
    buffer = supplied ? get_number(p, supplied + 16, 4) : 0;
    if (buffer && get_number(p, supplied + 20, 4) >= needed) {
        result = supplied;
        if ((uint64_t)buffer + needed > p->e->region_size) return dos_error(p, 120);
    } else {
        if (flags & 2u) return dos_error(p, 103); /* RDAF_NOALLOC */
        memory = allocate(p, needed + (supplied ? 0 : 32), 0x10001u);
        if (!memory) return dos_error(p, 103);
        result = supplied ? supplied : memory;
        buffer = memory + (supplied ? 0 : 32);
    }
    if (multi != DOS_ARG_MAX) {
        vector = buffer;
        buffer += 4 * (used + 1);
    }
    for (unsigned i = 0; i < used; ++i) {
        const char *word = items[i], *equals = strchr(word, '=');
        const size_t n = equals ? (size_t)(equals - word) : strlen(word);
        unsigned which;
        dos_option *opt;
        for (which = 0; which < count; ++which)
            if (*starts[i] != '"' && dos_keyword(&options[which], word, n)) break;
        if (which == count) {
            while (positional < count && (strpbrk(options[positional].modifiers, "KST") ||
                   (options[positional].count && positional != multi))) ++positional;
            if (positional == multi) {
                unsigned required = 0;
                for (unsigned j = multi + 1; j < count; ++j)
                    if (!options[j].count && strchr(options[j].modifiers, 'A') && !strchr(options[j].modifiers, 'K')) ++required;
                if (used - i <= required) ++positional;
            }
            if (positional >= count) { p->ioerr = 118; goto failed; }
            which = positional;
        } else {
            opt = &options[which];
            if (strpbrk(opt->modifiers, "ST")) {
                opt->value = strchr(opt->modifiers, 'T') && opt->value ? 0 : DOS_TRUE;
                ++opt->count;
                continue;
            }
            if (equals && equals[1]) word = equals + 1;
            else if (++i < used) word = items[i];
            else { p->ioerr = 117; goto failed; }
        }
        opt = &options[which];
        if (opt->count && which != multi) { p->ioerr = 118; goto failed; }
        if (strchr(opt->modifiers, 'F')) {
            word = starts[i] + (word - items[i]);
            i = used;
        }
        opt->value = dos_argument_value(p, opt, word, &buffer);
        if (!opt->value) goto failed;
        if (which == multi) {
            if (multiples >= 128) { p->ioerr = 118; goto failed; }
            store_number(p, vector + 4 * multiples++, opt->value);
            opt->value = vector;
        }
        ++opt->count;
    }
    if (multi < count) {
        /* Trailing switches may have left required positional values in
         * the multiple array. Take these from its end, as Copy does. */
        for (unsigned i = count; i > multi + 1 && multiples; --i) {
            dos_option *opt = &options[i - 1];
            if (opt->count || !strchr(opt->modifiers, 'A') || strpbrk(opt->modifiers, "KST")) continue;
            opt->value = get_number(p, vector + 4 * --multiples, 4);
            if (strchr(opt->modifiers, 'N') && !strchr(options[multi].modifiers, 'N')) {
                opt->value = dos_argument_value(p, opt, (const char *)p->e->region_data + opt->value, &buffer);
                if (!opt->value) goto failed;
            }
            opt->count = 1;
            --options[multi].count;
        }
        store_number(p, vector + 4 * multiples, 0);
        if (!multiples) options[multi].value = 0;
    }
    for (unsigned i = 0; i < count; ++i)
        if (!options[i].count && strchr(options[i].modifiers, 'A')) { p->ioerr = 116; goto failed; }
    for (unsigned i = 0; i < count; ++i) store_number(p, array + 4 * i, options[i].value);
    store_number(p, result + 12, memory);
    return result;
failed:
    release(p, memory);
    return 0;
}

static void dos_free_args(xxemul_amigaos *p, uint32_t args)
{
    if (args) {
        uint32_t memory = get_number(p, args + 12, 4);
        store_number(p, args + 12, 0);
        release(p, memory);
    }
}
