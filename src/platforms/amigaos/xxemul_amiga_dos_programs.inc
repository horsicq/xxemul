/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Load every executable through the regular HUNK loader. A seglist BPTR
 * points to its link word, so the first executable instruction follows it. */
typedef struct dos_segment {
    struct dos_segment *next;
    uint32_t id, users;
    int unload;
} dos_segment;

typedef struct dos_invocation {
    struct dos_invocation *next;
    dos_segment *segment;
    uint32_t task, memory, parent;
    uint32_t old_lower, old_upper, old_args, old_size;
    uint32_t close_input, close_output;
    xxemul_m68k_state caller;
    int nested, boolean;
} dos_invocation;

typedef struct dos_program {
    uint32_t seglist, entry, stack_size, input, output, cwd, exit_code, exit_data;
    int8_t priority;
    int unload, cli, asynchronous, close_input, close_output, copy_vars;
    char name[DOS_PATH], args[4096];
} dos_program;

static uint32_t dos_stream(xxemul_amigaos *p, unsigned output)
{
    return get_number(p, exec_task(p) + (output ? 160 : 156), 4);
}

static uint32_t dos_nil_stream(xxemul_amigaos *p)
{
    for (unsigned i = 2; i < FILE_COUNT; ++i) {
        if (p->files[i] || p->console[i] || p->comm[i]) continue;
        p->console[i] = 3;
        return handle(i);
    }
    return dos_error(p, 103);
}

static uint32_t dos_close(xxemul_amigaos *p, uint32_t fh)
{
    const int i = file_index(p, fh);
    int error;
    if (i < 0) return dos_error(p, 209);
    error = p->files[i] ? fclose(p->files[i]) : 0;
    p->files[i] = NULL;
    p->file_nodes[i] = NULL;
    if (i > 1) p->console[i] = 0;
    p->comm[i] = 0;
    p->ioerr = error ? 221 : 0;
    return error ? 0 : DOS_TRUE;
}

static dos_segment *dos_segment_at(xxemul_amigaos *p, uint32_t id)
{
    dos_segment *segment;
    for (segment = p->segments; segment; segment = segment->next)
        if (segment->id == id) return segment;
    return NULL;
}

static void dos_unload(xxemul_amigaos *p, uint32_t id)
{
    dos_segment **slot = &p->segments;
    while (*slot && (*slot)->id != id) slot = &(*slot)->next;
    if (*slot) {
        dos_segment *segment = *slot;
        if (segment->users) { segment->unload = 1; return; }
        *slot = segment->next;
        release(p, (id << 2) - 4);
        free(segment);
    }
}

static uint32_t dos_load(xxemul_amigaos *p, const char *name)
{
    char host[2048];
    dos_node *node;
    dos_segment *segment;
    amiga_block *b, *largest = NULL;
    xx_io_device *file;
    xxemul *image;
    xxemul_status status;
    int64_t size;
    uint8_t *bytes;
    uint32_t length, address;
    if (!name[0]) return dos_error(p, 205);
    node = dos_lookup(p, name, 1, 0);
    if (!node || !dos_host(p, node->name, host, 0)) return 0;
    if (node->protection & 2u) return dos_error(p, 222);
    for (b = p->blocks; b; b = b->next)
        if (!b->used && (!largest || b->size > largest->size)) largest = b;
    if (!largest) return dos_error(p, 103);
    file = xxemul_host_file_open(host, "rb");
    if (!file) return dos_error(p, 205);
    size = xx_io_total_size(file);
    if (size <= 0 || size > INT32_MAX) { xx_io_close(file); return dos_error(p, 235); }
    bytes = malloc((size_t)size);
    if (!bytes) { xx_io_close(file); return dos_error(p, 103); }
    if (xx_io_read(file, bytes, (size_t)size) != size) {
        xx_io_close(file);
        free(bytes);
        return dos_error(p, 212);
    }
    xx_io_close(file);
    image = xxemul_load_amigahunk(bytes, (size_t)size, largest->address, &status);
    free(bytes);
    if (!image) return dos_error(p, status == XXEMUL_STATUS_OUT_OF_MEMORY ? 103 : 235);
    length = image->amiga_hunk_end - image->amiga_hunk_base;
    address = length <= largest->size ? allocate_from(p, largest, length, 1) : 0;
    if (address) write_guest(p, address, image->region_data + address, length);
    xxemul_destroy(image);
    if (!address) return dos_error(p, 103);
    segment = calloc(1, sizeof(*segment));
    if (!segment) { release(p, address); return dos_error(p, 103); }
    segment->id = (address + 4) >> 2;
    segment->next = p->segments;
    p->segments = segment;
    p->ioerr = 0;
    return segment->id;
}

static void dos_program_tags(xxemul_amigaos *p, dos_program *program, uint32_t tags)
{
    for (unsigned i = 0; tags && i < 256; ++i) {
        const uint32_t tag = get_number(p, tags, 4), value = get_number(p, tags + 4, 4);
        if (!tag) break;
        tags += 8;
        switch (tag) {
            case 2: tags = value; break; /* TAG_MORE */
            case 3: tags += value * 8; break;
            case 0x80000021u: case 0x800003ecu: program->input = value; break;
            case 0x80000022u: case 0x800003edu: program->output = value; break;
            case 0x80000023u: program->asynchronous = value != 0; break; /* SYS_Asynch */
            case 0x800003e9u: program->seglist = value; break; /* NP_Seglist */
            case 0x800003eau: program->unload = value != 0; break;
            case 0x800003ebu: program->entry = value; break;
            case 0x800003eeu: program->close_input = value != 0; break;
            case 0x800003efu: program->close_output = value != 0; break;
            case 0x800003f2u: program->cwd = value; break;
            case 0x800003f3u: program->stack_size = value; break;
            case 0x800003f4u: case 0x800003fcu: guest_string(p, value, program->name, sizeof(program->name)); break;
            case 0x800003f5u: program->priority = (int8_t)value; break;
            case 0x800003f9u: program->copy_vars = value != 0; break;
            case 0x800003fau: program->cli = value != 0; break;
            case 0x800003fdu: guest_string(p, value, program->args, sizeof(program->args)); break;
            case 0x80000400u: program->exit_code = value; break; /* NP_ExitCode */
            case 0x80000401u: program->exit_data = value; break;
            default: break;
        }
    }
}

/* RunCommand borrows the caller's Process. A created process has its own
 * Process, MsgPort, CLI, command name, arguments, stack and Exec context. */
static uint32_t dos_start_program(xxemul_amigaos *p, dos_program *program, unsigned lvo)
{
    const uint32_t task = exec_task(p);
    const int nested = lvo == 504;
    const uint32_t entry = program->entry ? program->entry : (program->seglist << 2) + 4;
    const uint32_t length = (uint32_t)strlen(program->args);
    const uint32_t stack = (program->stack_size + 3u) & ~3u;
    const uint32_t prefix = nested ? 0 : 832;
    const uint32_t before = prefix + ((length + 4u) & ~3u);
    uint32_t memory, top, args;
    dos_invocation *run;
    if ((!program->entry && (!program->seglist || program->seglist >= p->e->region_size / 4)) ||
        (entry & 1u) || entry >= p->e->region_size) return dos_error(p, 235);
    if (stack < 8 || stack > p->e->region_size) return dos_error(p, 103);
    run = calloc(1, sizeof(*run));
    if (!run) return dos_error(p, 103);
    memory = allocate(p, before + stack, 0x10001u);
    if (!memory) { free(run); return dos_error(p, 103); }
    run->memory = memory;
    args = memory + prefix;
    top = memory + before + stack;
    write_guest(p, args, program->args, length + 1);
    store_number(p, top - 4, stack);
    if (nested) {
        xxemul_m68k_state *r = &p->e->m68k;
        run->task = task;
        run->nested = 1;
        run->caller = *r;
        run->caller.pc += 2; /* RTS after the RunCommand trap */
        run->old_lower = get_number(p, task + 58, 4);
        run->old_upper = get_number(p, task + 62, 4);
        run->old_size = get_number(p, task + 132, 4);
        run->old_args = get_number(p, task + 204, 4);
        store_number(p, task + 58, top - stack);
        store_number(p, task + 62, top);
        store_number(p, task + 132, stack);
        store_number(p, task + 204, args);
        store_number(p, top - 8, PROGRAM_EXIT_STUB);
        r->pc = entry;
        r->a[7] = r->usp = top - 8;
        r->a[0] = args;
        r->d[0] = length;
    } else {
        const uint32_t process = memory, cli = memory + 256, name = memory + 320;
        const size_t namesize = strlen(program->name);
        amiga_task *child;
        store_byte(p, process + 9, (uint8_t)program->priority);
        store_number(p, process + 10, name + 1);
        store_byte(p, name, (uint8_t)(namesize > 255 ? 255 : namesize));
        write_guest(p, name + 1, program->name, namesize);
        store_number(p, process + 54, top - 4);
        store_number(p, process + 58, top - stack);
        store_number(p, process + 62, top);
        if (!exec_add_task(p, process, entry, PROGRAM_EXIT_STUB)) {
            release(p, memory);
            free(run);
            return dos_error(p, 103);
        }
        run->task = process;
        child = exec_task_at(p, process);
        child->cpu.a[0] = args;
        child->cpu.d[0] = length;
        child->cwd = program->cwd;
        store_byte(p, process + 8, 13);
        store_byte(p, process + 100, 4);
        store_byte(p, process + 107, 8);
        store_number(p, process + 108, process);
        exec_list_init(p, process + 112);
        store_number(p, process + 132, stack);
        store_number(p, process + 144, top >> 2);
        store_number(p, process + 152, program->cwd);
        store_number(p, process + 156, program->input);
        store_number(p, process + 160, program->output);
        store_number(p, process + 168, DOS_HANDLER);
        store_number(p, process + 196, program->exit_code);
        store_number(p, process + 200, program->exit_data);
        store_number(p, process + 204, args);
        exec_list_init(p, process + 208);
        if (program->copy_vars) dos_copy_vars(p, process);
        if (program->cli) {
            store_number(p, process + 172, cli >> 2);
            store_number(p, cli + 16, name >> 2);
            store_number(p, cli + 28, program->input);
            store_number(p, cli + 32, program->input);
            store_number(p, cli + 48, program->output);
            store_number(p, cli + 52, stack / 4);
            store_number(p, cli + 56, program->output);
            store_number(p, cli + 60, program->seglist);
        }
        if (!program->asynchronous) {
            run->parent = task;
            run->boolean = lvo == 222;
            exec_block(p, TASK_CHILD, process);
        }
    }
    run->segment = dos_segment_at(p, program->seglist);
    if (run->segment) {
        ++run->segment->users;
        if (program->unload) run->segment->unload = 1;
    }
    if (program->close_input) run->close_input = program->input;
    if (program->close_output) run->close_output = program->output;
    run->next = p->programs;
    p->programs = run;
    p->ioerr = 0;
    return run->task;
}

static void dos_program_exit(xxemul_amigaos *p, uint32_t code)
{
    const uint32_t task = exec_task(p);
    dos_invocation **slot = &p->programs, *run;
    while (*slot && (*slot)->task != task) slot = &(*slot)->next;
    run = *slot;
    if (!run) {
        p->exit_code = (int32_t)code;
        stop(p, XXEMUL_STATUS_HALTED, NULL);
        return;
    }
    if (!run->nested && get_number(p, task + 196, 4)) {
        xxemul_m68k_state *r = &p->e->m68k;
        r->pc = get_number(p, task + 196, 4);
        store_number(p, task + 196, 0);
        r->d[0] = code;
        r->d[1] = get_number(p, task + 200, 4);
        r->a[7] -= 4;
        store_number(p, r->a[7], PROGRAM_EXIT_STUB);
        return;
    }
    *slot = run->next;
    if (run->nested) {
        p->e->m68k = run->caller;
        p->e->m68k.d[0] = code;
        store_number(p, task + 58, run->old_lower);
        store_number(p, task + 62, run->old_upper);
        store_number(p, task + 132, run->old_size);
        store_number(p, task + 204, run->old_args);
    } else {
        amiga_task *parent = exec_task_at(p, run->parent);
        if (parent && parent->wait == TASK_CHILD && parent->object == task) {
            parent->cpu.d[0] = run->boolean ? DOS_TRUE : code;
            parent->wait = TASK_READY;
        }
        dos_free_vars(p, task);
        exec_remove_task(p, task);
    }
    if (run->segment && !--run->segment->users && run->segment->unload) dos_unload(p, run->segment->id);
    if (run->close_input) dos_close(p, run->close_input);
    if (run->close_output) dos_close(p, run->close_output);
    release(p, run->memory);
    free(run);
}

/* Parse one external command in the guest namespace. Quoted names and
 * redirections are handled here. Command text is never sent to the host. */
static const char *dos_word(const char *s, char word[DOS_PATH])
{
    unsigned n = 0;
    int quoted = 0;
    while (*s == ' ' || *s == '\t') ++s;
    while (*s && (quoted || !isspace((unsigned char)*s))) {
        if (*s == '"') { quoted = !quoted; ++s; continue; }
        if (n + 1 >= DOS_PATH) return NULL;
        if (*s == '*' && s[1]) ++s;
        word[n++] = *s++;
    }
    word[n] = 0;
    return quoted ? NULL : s;
}

static int dos_command(xxemul_amigaos *p, dos_program *program, uint32_t address)
{
    char command[4096], path[DOS_PATH];
    const char *s;
    size_t length = 0;
    if (!address || !guest_string(p, address, command, sizeof(command))) return 0;
    s = dos_word(command, program->name);
    if (!s || !program->name[0]) return dos_error(p, 205);
    while (*s) {
        const char *start;
        while (*s == ' ' || *s == '\t') ++s;
        if (!*s || *s == '\n' || *s == ';') break;
        if (*s == '>' || *s == '<') {
            const int output = *s++ == '>';
            uint32_t temp, fh;
            s = dos_word(s, path);
            if (!s || !path[0]) return dos_error(p, 120);
            temp = allocate(p, (uint32_t)strlen(path) + 1, 1);
            if (!temp) return dos_error(p, 103);
            write_guest(p, temp, path, strlen(path) + 1);
            fh = open_file(p, temp, output ? 1006 : 1005);
            release(p, temp);
            if (!fh) return 0;
            if (output) { program->output = fh; program->close_output = 1; }
            else { program->input = fh; program->close_input = 1; }
            continue;
        }
        start = s;
        s = dos_word(start, path);
        if (!s || s == start || length + (size_t)(s - start) + 3 > sizeof(program->args)) return dos_error(p, 120);
        if (length) program->args[length++] = ' ';
        memcpy(program->args + length, start, (size_t)(s - start));
        length += (size_t)(s - start);
    }
    program->args[length] = '\n';
    program->args[length + 1] = 0;
    program->seglist = dos_load(p, program->name);
    program->unload = 1;
    return program->seglist != 0;
}

static void dos_program_call(xxemul_amigaos *p, unsigned lvo)
{
    xxemul_m68k_state *r = &p->e->m68k;
    const uint32_t a = r->d[1], b = r->d[2], c = r->d[3], d = r->d[4];
    dos_program program = {0};
    uint32_t task;
    program.cwd = p->cwd;
    program.copy_vars = 1;
    program.stack_size = STACK_SIZE;
    program.input = dos_stream(p, 0);
    program.output = dos_stream(p, 1);
    program.priority = (int8_t)get_number(p, exec_task(p) + 9, 1);
    switch (lvo) {
        case 150:
            r->d[0] = a && guest_string(p, a, program.name, sizeof(program.name)) ? dos_load(p, program.name) : 0;
            return;
        case 156: dos_unload(p, a); return;
        case 138:
            if (a) guest_string(p, a, program.name, sizeof(program.name));
            program.priority = (int8_t)b;
            program.seglist = c;
            program.stack_size = d;
            program.asynchronous = 1;
            break;
        case 498:
            program.asynchronous = 1;
            program.stack_size = 4000;
            program.unload = program.close_input = program.close_output = 1;
            program.input = program.output = 0;
            strcpy(program.name, "New Process");
            dos_program_tags(p, &program, a);
            if ((!program.entry) == (!program.seglist)) { r->d[0] = dos_error(p, 209); return; }
            if (!program.input) {
                program.input = dos_nil_stream(p);
                program.close_input = 1;
            }
            if (!program.output) {
                program.output = dos_nil_stream(p);
                program.close_output = 1;
            }
            if (!program.input || !program.output) goto failed;
            break;
        case 504:
            program.seglist = a;
            program.stack_size = b;
            if (d >= sizeof(program.args) || (d && !read_guest(p, c, program.args, d))) {
                p->ioerr = 120;
                r->d[0] = UINT32_MAX;
                return;
            }
            break;
        default: /* Execute, SystemTagList */
            program.cli = 1;
            if (lvo == 606) dos_program_tags(p, &program, b);
            else {
                if (b) program.input = b;
                if (c) program.output = c;
            }
            if (!dos_command(p, &program, a)) goto failed;
            break;
    }
    task = dos_start_program(p, &program, lvo);
    if (!task) goto failed;
    if (lvo == 138) r->d[0] = task + 92;
    else if (lvo == 498) r->d[0] = task;
    else if (lvo == 606 && program.asynchronous) r->d[0] = 0;
    return;
failed:
    if (program.close_input && program.input) dos_close(p, program.input);
    if (program.close_output && program.output) dos_close(p, program.output);
    if (program.unload && program.seglist) dos_unload(p, program.seglist);
    r->d[0] = lvo == 504 || lvo == 606 ? UINT32_MAX : 0;
}

static void dos_programs_destroy(xxemul_amigaos *p)
{
    while (p->programs) {
        dos_invocation *program = p->programs;
        p->programs = program->next;
        free(program);
    }
    while (p->segments) {
        dos_segment *segment = p->segments;
        p->segments = segment->next;
        free(segment);
    }
}
