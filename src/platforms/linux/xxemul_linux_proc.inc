/* Read-only Linux proc files. Open descriptors hold a snapshot of the guest;
 * seek and partial reads use the normal in-memory file path. */
static int linux_proc_path(const char *path)
{
    return !strcmp(path, "/proc/self/maps") || !strcmp(path, "/proc/self/stat") || !strcmp(path, "/proc/cpuinfo");
}

static int linux_proc_append(linux_file *file, const char *line)
{
    const size_t size = strlen(line), offset = file->size;
    if (!linux_file_reserve(file, offset + size)) return 0;
    memcpy(file->data + offset, line, size);
    return 1;
}

static int linux_proc_cpuinfo(const xxemul_linux_process *process, linux_file *file)
{
    const char *model;
    char line[256];
    switch (process->emulator->arch) {
        case XXEMUL_ARCH_ARM: model = process->is_64 ? "AArch64" : "ARMv7"; break;
        case XXEMUL_ARCH_X86: model = process->is_64 ? "x86_64" : "i686"; break;
        case XXEMUL_ARCH_RISCV: model = process->is_64 ? "RV64" : "RV32"; break;
        case XXEMUL_ARCH_MIPS: model = process->is_64 ? "MIPS64" : "MIPS32"; break;
        case XXEMUL_ARCH_PPC: model = process->is_64 ? "PowerPC64" : "PowerPC"; break;
        case XXEMUL_ARCH_SPARC: model = process->is_64 ? "SPARC64" : "SPARC"; break;
        default: return 0;
    }
    snprintf(line, sizeof(line), "processor\t: 0\nmodel name\t: xxemul %s\n\n", model);
    return linux_proc_append(file, line);
}

static int linux_proc_stat(const xxemul_linux_process *process, linux_file *file)
{
    const xxemul *cpu = process->emulator;
    const char *name = strrchr(process->self_path, '/');
    uint64_t fields[53] = {0};
    char line[96];
    unsigned index;
    name = name ? name + 1 : process->self_path;
    snprintf(line, sizeof(line), "%u (%.15s) R", process->tux ? process->pid : 1000u, name);
    if (!linux_proc_append(file, line)) return 0;
    /* Keep the proc(5) field numbers. Unavailable accounting values are zero. */
    fields[4] = process->tux ? process->parent : 1000u;
    fields[5] = process->tux ? process->group : 1000u;
    fields[6] = process->tux ? process->session : 1000u;
    fields[18] = 20;
    if (process->tux) {
        for (index = 0; index < BSD_MAX_THREADS; ++index)
            if (process->threads[index].state) ++fields[20];
    }
    if (!fields[20]) fields[20] = 1;
    fields[23] = cpu->region_size;
    for (int i = 0; i < process->map_limit; ++i)
        if (process->maps[i].used) fields[23] += process->maps[i].size;
    fields[24] = fields[23] / LINUX_PAGE;
    fields[25] = process->is_64 ? UINT64_MAX : UINT32_MAX;
    fields[26] = cpu->region_address;
    const xxemul_elf_shared_info *image = xxemul_elf_primary_get_info(cpu);
    fields[27] = fields[26] + (image ? image->image_size : process->self_size);
    fields[28] = cpu->region_address + cpu->region_size;
    fields[47] = process->brk_base;
    for (index = 4; index <= 52; ++index) {
        snprintf(line, sizeof(line), " %" PRIu64, fields[index]);
        if (!linux_proc_append(file, line)) return 0;
    }
    return linux_proc_append(file, "\n");
}

typedef struct linux_proc_span {
    uint64_t start, end, offset;
    const char *name;
    unsigned flags;
} linux_proc_span;

static int linux_proc_compare(const void *left, const void *right)
{
    const uint64_t a = *(const uint64_t *)left, b = *(const uint64_t *)right;
    return (a > b) - (a < b);
}

static int linux_proc_maps(xxemul_linux_process *process, linux_file *file)
{
    const xxemul *cpu = process->emulator;
    const xxemul_elf_shared_info *image = xxemul_elf_primary_get_info(cpu);
    const int width = process->is_64 ? 16 : 8;
    const unsigned word = process->is_64 ? 8u : 4u;
    const uint64_t top = cpu->region_address + cpu->region_size;
    uint64_t phdr, stride, count, bias, end = cpu->region_address;
    const uint8_t *copy;
    /* linux_phdr_info validates the header range and limits it to 256 entries. */
    linux_proc_span spans[256 + 2];
    uint64_t edges[2 * (256 + 2 + LINUX_MAX_MAPS)];
    size_t used = 0, points = 0;
    char line[1280];
    if (linux_phdr_info(process, &phdr, &stride, &count, &bias, &copy)) {
        const uint64_t offset = linux_load_value(process, process->self_data + (process->is_64 ? 32 : 28), word);
        for (uint64_t i = 0; i < count; ++i) {
            const uint8_t *ph = process->self_data + offset + i * stride;
            if (linux_load_value(process, ph, 4) != 1) continue; /* PT_LOAD */
            const uint64_t address = linux_load_value(process, ph + (process->is_64 ? 16 : 8), word);
            const uint64_t length = linux_load_value(process, ph + (process->is_64 ? 40 : 20), word);
            const uint64_t begin = address + bias;
            if (!length || begin < bias || begin < cpu->region_address || begin >= top || length > top - begin) continue;
            uint64_t limit = linux_align_up(begin + length, LINUX_PAGE);
            if (limit > top || limit < begin) limit = top;
            if (limit > end) end = limit;
            spans[used++] = (linux_proc_span){
                begin & ~(LINUX_PAGE - 1), limit,
                linux_load_value(process, ph + (process->is_64 ? 8 : 4), word) & ~(LINUX_PAGE - 1),
                process->self_path, (unsigned)linux_load_value(process, ph + (process->is_64 ? 4 : 24), 4)};
        }
    }
    if (image && image->stack_size) end = image->stack_address;
    if (image && image->auxiliary_size) {
        spans[used++] = (linux_proc_span){image->auxiliary_address, image->auxiliary_address + image->auxiliary_size, 0, "", 6};
    }
    if (end < top) spans[used++] = (linux_proc_span){end, top, 0, "[stack]", 6};
    for (size_t i = 0; i < used; ++i) {
        edges[points++] = spans[i].start;
        edges[points++] = spans[i].end;
    }
    for (int i = 0; i < process->map_limit; ++i) {
        const linux_map *map = &process->maps[i];
        if (!map->used) continue;
        edges[points++] = map->base;
        edges[points++] = map->base + map->size;
    }
    /* A fixed mapping can hide part of an older mapping or image segment.
     * Split at each boundary and use the same precedence as guest reads. */
    qsort(edges, points, sizeof(edges[0]), linux_proc_compare);
    for (size_t i = 1; i < points; ++i) {
        const uint64_t low = edges[i - 1], high = edges[i];
        const char *name = NULL;
        unsigned flags = 6;
        uint64_t offset = 0;
        if (low == high) continue;
        const linux_map *map = linux_find_map(process, low);
        if (map) {
            name = map->base == process->brk_base ? "[heap]" : "";
            offset = map->file_offset + low - map->base;
        } else {
            for (size_t j = used; j > 0; --j) {
                const linux_proc_span *span = &spans[j - 1];
                if (low < span->start || low >= span->end) continue;
                name = span->name;
                flags = span->flags;
                offset = span->offset + low - span->start;
                break;
            }
        }
        if (!name) continue;
        snprintf(line, sizeof(line), "%0*" PRIx64 "-%0*" PRIx64 " %c%c%c%c %08" PRIx64 " 00:00 0 %s\n",
                 width, low, width, high, flags & 4 ? 'r' : '-', flags & 2 ? 'w' : '-', flags & 1 ? 'x' : '-',
                 map && (map->shared || map->common) ? 's' : 'p', offset, name);
        if (!linux_proc_append(file, line)) return 0;
    }
    return 1;
}

static int linux_proc_read(xxemul_linux_process *process, linux_file *file, const char *path)
{
    if (!strcmp(path, "/proc/self/maps")) return linux_proc_maps(process, file);
    if (!strcmp(path, "/proc/self/stat")) return linux_proc_stat(process, file);
    return linux_proc_cpuinfo(process, file);
}
