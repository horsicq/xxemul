/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Linux programs for x86, ARM, PowerPC, RISC-V and MIPS as processes: fork, clone, exec,
 * wait, pipes, signals, threads and what a shell asks for, over the code shared
 * with the BSDs (xxemul_bsd_processes.inc). Included by xxemul_linux.c after
 * xxemul_openbsd.inc. Linux for the other processors stays with the dispatchers
 * of xxemul_linux.c: one process.
 *
 * The processors number the calls differently. Here every call has the
 * number of x86-64; the tables translate the others. Calls whose 64-bit
 * arguments take two registers are handled before that (tux_narrow). */

#define TUX_NEVER(process) (UINT64_C(1) << 8 | UINT64_C(1) << (BSD_SIGSTOP(process) - 1u)) /* KILL and STOP are never blocked */
#define TUX_HERE UINT64_C(0xffffff9c)                    /* AT_FDCWD */

typedef struct tux_number {
    uint16_t number, call;
} tux_number;

/* i386, and ARM where it has the same number: below 256 */
static const tux_number tux_i386[] = {
    {1, 60}, {2, 57}, {3, 0}, {4, 1}, {5, 2}, {6, 3}, {9, 86}, {10, 87}, {11, 59}, {12, 80}, {13, 201}, {14, 133}, {15, 90}, {16, 94}, {20, 39}, {23, 105}, {24, 102},
    {27, 37}, {29, 34}, {30, 132}, {33, 21}, {34, 141}, {36, 162}, {37, 62}, {38, 82}, {39, 83}, {40, 84}, {41, 32}, {42, 22}, {43, 100}, {45, 12}, {46, 106}, {47, 104},
    {49, 107}, {50, 108}, {54, 16}, {55, 72}, {57, 109}, {60, 95}, {63, 33}, {64, 110}, {65, 111}, {66, 112}, {70, 113}, {71, 114}, {75, 160}, {76, 97}, {77, 98},
    {78, 96}, {80, 115}, {81, 116}, {83, 88}, {85, 89}, {91, 11}, {92, 76}, {93, 77}, {94, 91}, {95, 93}, {96, 140}, {97, 141}, {104, 38}, {105, 36}, {114, 61},
    {116, 99}, {118, 74}, {120, 56}, {122, 63}, {125, 10}, {126, 0xffff}, {132, 121}, {133, 81}, {142, 23}, {143, 73}, {144, 26}, {145, 19}, {146, 20}, {147, 124}, {148, 75},
    {150, 149}, {151, 150}, {152, 151}, {153, 152}, {158, 24}, {162, 35}, {163, 25}, {164, 117}, {165, 118}, {168, 7}, {170, 119}, {171, 120}, {172, 157}, {173, 15},
    {174, 13}, {175, 14}, {176, 127}, {177, 128}, {179, 130}, {182, 92}, {183, 79}, {186, 131}, {187, 40}, {190, 58}, {191, 97}, {195, 4}, {196, 6}, {197, 5}, {198, 94},
    {199, 102}, {200, 104}, {201, 107}, {202, 108}, {203, 113}, {204, 114}, {205, 115}, {206, 116}, {207, 93}, {208, 117}, {209, 118}, {210, 119}, {211, 120}, {212, 92},
    {213, 105}, {214, 106}, {220, 217}, {221, 72}, {224, 186}, {238, 200}, {240, 202}, {242, 204}};
/* i386 only */
static const tux_number tux_i386_high[] = {
    {219, 28}, {252, 231}, {258, 218}, {265, 228}, {266, 229}, {267, 230}, {270, 234}, {271, 235}, {284, 247}, {295, 257}, {296, 258}, {297, 259}, {298, 260},
    {300, 262}, {301, 263}, {302, 264}, {303, 265}, {304, 266}, {305, 267}, {306, 268}, {307, 269}, {308, 270}, {309, 271}, {311, 273}, {320, 280}, {330, 292}, {331, 293},
    {340, 302}, {353, 316}, {355, 318}, {356, 319}, {358, 322}, {359, 41}, {361, 49}, {362, 42}, {363, 50}, {364, 288}, {365, 55}, {366, 54}, {367, 51},
    {368, 52}, {369, 44}, {371, 45}, {373, 48}, {383, 332}, {386, 334}};
/* ARM only */
static const tux_number tux_arm[] = {
    {217, 217}, {220, 28}, {248, 231}, {256, 218}, {263, 228}, {264, 229}, {265, 230}, {268, 234}, {269, 235}, {280, 247}, {281, 41}, {282, 49}, {283, 42}, {284, 50},
    {285, 43}, {286, 51}, {287, 52}, {289, 44}, {290, 44}, {291, 45}, {292, 45}, {293, 48}, {294, 54}, {295, 55}, {322, 257}, {323, 258}, {324, 259}, {325, 260}, {327, 262},
    {328, 263}, {329, 264}, {330, 265}, {331, 266}, {332, 267}, {333, 268}, {334, 269}, {335, 270}, {336, 271}, {338, 273}, {348, 280}, {358, 292}, {359, 293}, {366, 288},
    {369, 302}, {382, 316}, {384, 318}, {385, 319}, {387, 322}, {397, 332}, {398, 334}};
/* Linux on 32-bit and 64-bit PowerPC. The low numbers mostly follow
 * i386, but the rt_signal, thread and later calls have their own numbers. */
static const tux_number tux_ppc[] = {
    {1, 60}, {2, 57}, {3, 0}, {4, 1}, {5, 2}, {6, 3}, {7, 61}, {19, 8}, {20, 39}, {24, 102}, {27, 37}, {29, 34}, {37, 62}, {41, 32}, {42, 22}, {45, 12},
    {47, 104}, {49, 107}, {50, 108}, {54, 16}, {55, 72}, {57, 109}, {63, 33}, {64, 110}, {65, 111}, {66, 112}, {78, 96}, {85, 89}, {90, 9}, {91, 11}, {114, 61},
    {119, 15}, {120, 56}, {122, 63}, {125, 10}, {132, 121}, {145, 19}, {146, 20}, {158, 24}, {162, 35}, {163, 25}, {171, 157}, {172, 15}, {173, 13}, {174, 14},
    {175, 127}, {176, 128}, {178, 130}, {185, 131}, {189, 58}, {205, 28}, {207, 186}, {208, 200}, {221, 202}, {223, 204}, {232, 218}, {234, 231}, {246, 228},
    {247, 229}, {248, 230}, {250, 234}, {272, 247}, {286, 257}, {296, 267}, {300, 273}, {316, 292}, {317, 293}, {325, 302}};
/* MIPS has separate o32 and n64 number spaces. Keep file layouts,
 * set_thread_area and mmap flags in the existing MIPS dispatchers. */
static const tux_number tux_mips32[] = {
    {4001, 60}, {4002, 57}, {4003, 0}, {4004, 1}, {4006, 3}, {4007, 61}, {4020, 39}, {4027, 37}, {4029, 34}, {4037, 62}, {4041, 32}, {4042, 22},
    {4055, 72}, {4063, 33}, {4064, 110}, {4075, 160}, {4076, 97}, {4078, 96}, {4114, 61}, {4120, 56}, {4122, 63}, {4145, 19}, {4146, 20},
    {4162, 24}, {4166, 35}, {4167, 25}, {4192, 157}, {4193, 15}, {4194, 13}, {4195, 14}, {4196, 127}, {4197, 128}, {4199, 130}, {4206, 131},
    {4222, 186}, {4236, 200}, {4238, 202}, {4240, 204}, {4246, 231}, {4252, 218}, {4263, 228}, {4264, 229}, {4265, 230}, {4266, 234}, {4278, 247},
    {4309, 273}, {4327, 292}, {4328, 293}, {4338, 302}};
static const tux_number tux_mips64[] = {
    {5000, 0}, {5001, 1}, {5003, 3}, {5013, 13}, {5014, 14}, {5018, 19}, {5019, 20}, {5021, 22}, {5023, 24}, {5024, 25}, {5031, 32}, {5032, 33}, {5033, 34}, {5034, 35},
    {5037, 37}, {5038, 39}, {5055, 56}, {5056, 57}, {5058, 60}, {5059, 61}, {5060, 62}, {5061, 63}, {5094, 96}, {5108, 110}, {5125, 127},
    {5126, 128}, {5128, 130}, {5129, 131}, {5153, 157}, {5178, 186}, {5192, 200}, {5194, 202}, {5196, 204}, {5205, 231}, {5211, 15}, {5212, 218},
    {5222, 228}, {5223, 229}, {5224, 230}, {5225, 234}, {5237, 247}, {5268, 273}, {5286, 292}, {5287, 293}, {5297, 302}};
/* The calls with 64-bit times of the 32-bit systems. */
static const tux_number tux_time64[] = {{403, 228}, {406, 229}, {407, 230}, {412, 280}, {413, 270}, {414, 271}, {421, 128}, {422, 202}};
static const tux_number tux_arm64[] = {
    {17, 79}, {19, 290}, {20, 291}, {21, 233}, {22, 281}, {23, 32}, {24, 292}, {25, 72}, {26, 294}, {27, 254}, {28, 255}, {29, 16}, {32, 73}, {33, 259}, {34, 258}, {35, 263}, {36, 266}, {37, 265}, {38, 264}, {43, 137}, {44, 138}, {45, 76},
    {46, 77}, {48, 269}, {49, 80}, {50, 81}, {52, 91}, {53, 268}, {54, 260}, {55, 93}, {56, 257}, {57, 3}, {59, 293}, {61, 217}, {62, 8}, {63, 0}, {64, 1}, {65, 19},
    {66, 20}, {67, 17}, {68, 18}, {69, 295}, {70, 296}, {71, 40}, {72, 270}, {73, 271}, {74, 289}, {78, 267}, {79, 262}, {80, 5}, {81, 162}, {82, 74}, {83, 75}, {85, 283}, {86, 286}, {87, 287}, {88, 280},
    {93, 60}, {94, 231}, {95, 247}, {96, 218}, {98, 202}, {99, 273}, {101, 35}, {102, 36}, {103, 38}, {113, 228}, {114, 229}, {115, 230}, {123, 204}, {124, 24},
    {129, 62}, {130, 200}, {131, 234}, {132, 131}, {133, 130}, {134, 13}, {135, 14}, {136, 127}, {137, 128}, {139, 15}, {140, 141}, {141, 140}, {143, 114}, {144, 106},
    {145, 113}, {146, 105}, {147, 117}, {148, 118}, {149, 119}, {150, 120}, {153, 100}, {154, 109}, {155, 121}, {156, 124}, {157, 112}, {158, 115}, {159, 116}, {160, 63},
    {163, 97}, {164, 160}, {165, 98}, {166, 95}, {167, 157}, {168, 309}, {169, 96}, {172, 39}, {173, 110}, {174, 102}, {175, 107}, {176, 104}, {177, 108}, {178, 186}, {179, 99},
    {198, 41}, {199, 53}, {200, 49}, {201, 50}, {202, 43}, {203, 42}, {204, 51}, {205, 52}, {206, 44}, {207, 45}, {208, 54}, {209, 55}, {210, 48}, {214, 12}, {215, 11}, {216, 25},
    {220, 56}, {221, 59}, {222, 9}, {223, 221}, {226, 10}, {227, 26}, {228, 149}, {229, 150}, {230, 151}, {231, 152}, {233, 28}, {242, 288}, {260, 61}, {261, 302},
    {276, 316}, {278, 318}, {279, 319}, {281, 322}, {291, 332}, {293, 334}};

static uint32_t tux_find(const tux_number *table, size_t count, uint32_t number)
{
    size_t low = 0, high = count;
    while (low < high) {
        const size_t middle = (low + high) / 2u;
        if (table[middle].number < number) low = middle + 1u;
        else high = middle;
    }
    return low < count && table[low].number == number ? table[low].call : UINT32_MAX;
}
#define TUX_FIND(table, number) tux_find(table, sizeof(table) / sizeof(table[0]), number)

/* ---- stat ----------------------------------------------------------------- */

typedef struct tux_file {
    uint64_t size, inode, device, modified;
    unsigned mode;
} tux_file;

/* A program or a script may be executed; the host does not know that. */
static unsigned tux_file_mode(const uint8_t *head, size_t size)
{
    return size >= 4u && (!memcmp(head, "\177ELF", 4) || (head[0] == '#' && head[1] == '!')) ? 0100755u : 0100644u;
}

static uint64_t tux_now(xxemul_linux_process *process)
{
    return freebsd_now(process) + freebsd_epoch(process) * 1000000000u;
}

static void linux_file_changed(xxemul_linux_process *process, linux_file *file)
{
    if (process->tux) {
        file->modified = tux_now(process);
        if (file->guest_path[0]) tux_notify(process, file->guest_path, 2u, 0); /* IN_MODIFY */
    }
}

/* Whether `host`, as freebsd_find gave it, is a name on the host and not on a disk image. */
static int tux_on_host(const xxemul_linux_process *process, const char *path, const char *host)
{
    char again[1100];
    return freebsd_host_path(process, path, again, sizeof(again)) && !strcmp(again, host);
}

static uint64_t tux_by_descriptor(xxemul_linux_process *process, int fd, tux_file *found)
{
    const linux_file *file = linux_fd(process, fd);
    memset(found, 0, sizeof(*found));
    found->inode = 1u;
    found->modified = freebsd_epoch(process) * 1000000000u;
    if (linux_stdio(process, fd) >= 0) { /* a terminal, or what the host gave: a pipe */
        const int terminal = xxemul_console_interactive(process->emulator);
        found->mode = terminal ? 0020620u : 0010600u;
        found->device = terminal ? 0x500u : 0u;
        found->inode = terminal ? 3u : 4u + (unsigned)linux_stdio(process, fd);
        return 0;
    }
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    found->size = file->directory ? 4096u : file->pipe ? 0u : file->size;
    found->mode = file->comm_port >= 0 ? 0020620u : file->net_sock >= 0 ? 0140777u : file->pipe ? 0010600u : file->directory ? 0040755u : file->discard ? 0020666u : tux_file_mode(file->data, file->size);
    if (file->kind >= BSD_LOCAL_STREAM) {
        found->size = 0;
        found->mode = file->kind >= TUX_EVENTFD ? 0600u : file->kind >= BSD_PTY_MASTER ? 0020620u : 0140777u;
    }
    if (linux_proc_path(file->guest_path)) found->mode = 0100444u;
    found->device = file->discard == 1 ? 0x103u : file->discard == 2 ? 0x105u : file->discard ? 0x109u : 0u;
    if (file->dirty && file->modified) found->modified = file->modified;
    else if (file->host_path[0] && !file->image_backed) (void)xxemul_host_file_modified(file->host_path, &found->modified, 0);
    found->inode = file->host_path[0] ? bsd_file_inode(process, file->host_path) :
                   file->inode_hash ? file->inode_hash : 8u + (uint64_t)process->fd_table[fd];
    if (file->host_path[0]) found->mode = tux_mode(process, file->host_path, found->mode);
    if (file->host_path[0] && !file->image_backed && linux_read_only(process, file->host_path)) found->mode &= ~0222u;
    else if (file->detached_mode) found->mode = (found->mode & 0170000u) | (file->detached_mode & 07777u);
    return 0;
}

static uint64_t tux_by_name(xxemul_linux_process *process, uint64_t directory, uint64_t name, uint64_t flags, tux_file *found)
{
    char path[1100], host[1100];
    uint64_t error;
    int kind, on_host;
    if ((flags & 0x1000u) && (!name || (linux_guest_string(process, name, path, sizeof(path)) && !path[0]))) { /* EMPTY_PATH */
        if ((uint32_t)directory != (uint32_t)TUX_HERE) return tux_by_descriptor(process, (int)(int32_t)directory, found);
        snprintf(path, sizeof(path), ".");
    } else {
        error = freebsd_path_at(process, directory, name, path, sizeof(path));
        if (error) return error;
    }
    memset(found, 0, sizeof(*found));
    found->modified = freebsd_epoch(process) * 1000000000u;
    if (process->family && process->family->links) {
        const bsd_link_entry *entry;
        error = bsd_resolve_links(process, path, !(flags & 0x100u)); /* AT_SYMLINK_NOFOLLOW */
        if (error) return error;
        entry = bsd_link_at(process, path);
        if (entry && entry->kind == BSD_LINK_ALIAS) strcpy(path, entry->target);
        else if (entry && (entry->kind == BSD_LINK_SYMLINK || entry->kind == TUX_LINK_FIFO)) {
            found->inode = entry->inode;
            found->mode = entry->kind == BSD_LINK_SYMLINK ? 0120777u : 0010000u | entry->fifo_mode;
            found->size = entry->kind == BSD_LINK_SYMLINK ? strlen(entry->target) : 0;
            return 0;
        }
    }
    if (linux_proc_path(path)) {
        found->mode = 0100444u;
        found->inode = freebsd_inode(path);
        return 0;
    }
    if (!strncmp(path, "/proc/self/fd/", 14) || !strncmp(path, "/dev/fd/", 8)) {
        const char *digits = strrchr(path, '/') + 1;
        if (*digits >= '0' && *digits <= '9') return tux_by_descriptor(process, atoi(digits), found);
    }
    if (!strncmp(path, "/dev/", 5)) {
        static const struct { const char *name; uint16_t device; } known[] = {{"null", 0x103}, {"zero", 0x105}, {"random", 0x108}, {"urandom", 0x109}, {"tty", 0x500}, {"console", 0x501}, {"ptmx", 0x502}};
        size_t i;
        for (i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
            if (!strcmp(path + 5, known[i].name)) {
                found->mode = 0020666u;
                found->device = known[i].device;
                found->inode = known[i].device == 0x500u ? 3u : 0x1000u + known[i].device;
                return 0;
            }
        if (!strcmp(path + 5, "stdin") || !strcmp(path + 5, "stdout") || !strcmp(path + 5, "stderr"))
            return tux_by_descriptor(process, path[8] == 'i' ? 0 : path[8] == 'o' ? 1 : 2, found);
    }
    kind = freebsd_find(process, path, host, sizeof(host), &found->size);
    if (!kind) return linux_error(LINUX_ENOENT);
    on_host = tux_on_host(process, path, host);
    if (on_host) (void)xxemul_host_file_modified(host, &found->modified, 0);
    if (kind == 2) found->size = 4096u;
    else {
        unsigned i; /* one that is open has the size it was given: the host sees it when it is closed */
        for (i = 3; i < LINUX_MAX_FILES; ++i)
            if (process->files[i].open && process->files[i].dirty && !process->files[i].image_backed && !strcmp(process->files[i].host_path, host)) {
                found->size = process->files[i].size;
                if (process->files[i].modified) found->modified = process->files[i].modified;
                break;
            }
        if (i < LINUX_MAX_FILES) found->mode = tux_file_mode(process->files[i].data, process->files[i].size);
        else {
            uint8_t head[4];
            xx_io_device *io = on_host ? xxemul_host_file_open(host, "rb") : NULL;
            found->mode = 0100644u;
            if (io != NULL) {
                if (xx_io_read(io, head, sizeof(head)) == (ssize_t)sizeof(head)) found->mode = tux_file_mode(head, sizeof(head));
                xx_io_close(io);
            }
        }
    }
    if (kind == 2) found->mode = 0040755u;
    found->mode = tux_mode(process, host, found->mode);
    if (kind == 1 && on_host && linux_read_only(process, host)) found->mode &= ~0222u;
    found->inode = bsd_file_inode(process, host);
    return 0;
}

/* The three times: last access, change of the data, change of the rest. */
static void tux_put_times(const xxemul_linux_process *process, uint8_t *data, unsigned at, unsigned width, uint64_t time)
{
    unsigned i;
    for (i = 0; i < 3u; ++i, at += 2u * width) {
        linux_put_value(process, data, at, time / 1000000000u, width);
        linux_put_value(process, data, at + width, time % 1000000000u, width);
    }
}

/* struct stat; on the 32-bit systems struct stat64, or the old one. */
static uint64_t tux_put_stat(xxemul_linux_process *process, uint64_t address, const tux_file *found, int old)
{
    const int generic = process->emulator->arch == XXEMUL_ARCH_ARM || process->emulator->arch == XXEMUL_ARCH_RISCV;
    const unsigned links = bsd_link_count(process, found->inode);
    const uint64_t blocks = (found->size + 511u) / 512u;
    uint8_t data[144];
    size_t length;
    memset(data, 0, sizeof(data));
    if (process->is_64) {
        length = generic ? 128u : 144u;
        linux_put_value(process, data, 0, 1, 8);
        linux_put_value(process, data, 8, found->inode, 8);
        if (generic) {
            linux_put_value(process, data, 16, found->mode, 4);
            linux_put_value(process, data, 20, links, 4);
            linux_put_value(process, data, 24, 1000, 4);
            linux_put_value(process, data, 28, 1000, 4);
            linux_put_value(process, data, 32, found->device, 8);
            linux_put_value(process, data, 56, 4096, 4);
        } else {
            linux_put_value(process, data, 16, links, 8);
            linux_put_value(process, data, 24, found->mode, 4);
            linux_put_value(process, data, 28, 1000, 4);
            linux_put_value(process, data, 32, 1000, 4);
            linux_put_value(process, data, 40, found->device, 8);
            linux_put_value(process, data, 56, 4096, 8);
        }
        linux_put_value(process, data, 48, found->size, 8);
        linux_put_value(process, data, 64, blocks, 8);
        tux_put_times(process, data, 72, 8, found->modified);
    } else if (old) {
        length = 64u;
        linux_put_value(process, data, 0, 1, 4);
        linux_put_value(process, data, 4, found->inode, 4);
        linux_put_value(process, data, 8, found->mode, 2);
        linux_put_value(process, data, 10, links, 2);
        linux_put_value(process, data, 12, 1000, 2);
        linux_put_value(process, data, 14, 1000, 2);
        linux_put_value(process, data, 16, found->device, 4);
        linux_put_value(process, data, 20, found->size, 4);
        linux_put_value(process, data, 24, 4096, 4);
        linux_put_value(process, data, 28, blocks, 4);
        tux_put_times(process, data, 32, 4, found->modified);
    } else {
        length = generic ? 104u : 96u; /* ARM aligns 64-bit fields */
        linux_put_value(process, data, 0, 1, 8);
        linux_put_value(process, data, 12, found->inode, 4);
        linux_put_value(process, data, 16, found->mode, 4);
        linux_put_value(process, data, 20, links, 4);
        linux_put_value(process, data, 24, 1000, 4);
        linux_put_value(process, data, 28, 1000, 4);
        linux_put_value(process, data, 32, found->device, 8);
        linux_put_value(process, data, generic ? 48 : 44, found->size, 8);
        linux_put_value(process, data, generic ? 56 : 52, 4096, 4);
        linux_put_value(process, data, generic ? 64 : 56, blocks, 8);
        tux_put_times(process, data, generic ? 72 : 64, 4, found->modified);
        linux_put_value(process, data, generic ? 96 : 88, found->inode, 8);
    }
    return linux_guest_write(process, address, data, length) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t tux_stat(xxemul_linux_process *process, uint64_t directory, uint64_t name, uint64_t flags, uint64_t address, int old)
{
    tux_file found;
    const uint64_t error = tux_by_name(process, directory, name, flags, &found);
    return error ? error : tux_put_stat(process, address, &found, old);
}

static uint64_t tux_fstat(xxemul_linux_process *process, int fd, uint64_t address, int old)
{
    tux_file found;
    const uint64_t error = tux_by_descriptor(process, fd, &found);
    return error ? error : tux_put_stat(process, address, &found, old);
}

static uint64_t tux_statx(xxemul_linux_process *process, const uint64_t *args)
{
    uint8_t data[256];
    tux_file found;
    unsigned i;
    const uint64_t error = tux_by_name(process, args[0], args[1], args[2], &found);
    if (error) return error;
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, 0x7ffu, 4);
    linux_put_value(process, data, 4, 4096u, 4);
    linux_put_value(process, data, 16, bsd_link_count(process, found.inode), 4);
    linux_put_value(process, data, 20, 1000u, 4);
    linux_put_value(process, data, 24, 1000u, 4);
    linux_put_value(process, data, 28, found.mode, 2);
    linux_put_value(process, data, 32, found.inode, 8);
    linux_put_value(process, data, 40, found.size, 8);
    linux_put_value(process, data, 48, (found.size + 511u) / 512u, 8);
    for (i = 0; i < 4u; ++i) { /* access, birth, change, data */
        linux_put_value(process, data, 64u + i * 16u, found.modified / 1000000000u, 8);
        linux_put_value(process, data, 72u + i * 16u, found.modified % 1000000000u, 4);
    }
    linux_put_value(process, data, 128, found.device >> 8, 4);
    linux_put_value(process, data, 132, found.device & 255u, 4);
    linux_put_value(process, data, 140, 1u, 4);
    return linux_guest_write(process, args[4], data, sizeof(data)) ? 0 : linux_error(LINUX_EFAULT);
}

/* The time of the last change: `unit` 1 for struct timespec, 1000 for timeval, 0 for whole seconds. */
static uint64_t tux_utimes(xxemul_linux_process *process, uint64_t directory, uint64_t name, uint64_t times, unsigned unit, int nofollow)
{
    const unsigned width = process->is_64 || process->wide_time ? 8u : 4u;
    uint64_t seconds, fraction = 0, value = tux_now(process), error;
    char path[1100], host[1100];
    tux_file found;
    if (times) {
        times += unit ? 2u * width : width;
        if (!linux_guest_value(process, times, width, &seconds) || (unit && !linux_guest_value(process, times + width, process->is_64 ? 8u : 4u, &fraction))) return linux_error(LINUX_EFAULT);
        if (width == 4u) seconds = (uint64_t)(int64_t)(int32_t)seconds;
        if (unit != 1u || fraction != 0x3fffffffu) { /* UTIME_NOW */
            if (unit == 1u && fraction == 0x3ffffffeu) value = 0; /* UTIME_OMIT */
            else {
                if (unit && fraction >= 1000000000u / unit) return linux_error(LINUX_EINVAL);
                if ((int64_t)seconds < 0) seconds = 0;
                if (seconds > UINT64_C(4000000000)) seconds = UINT64_C(4000000000);
                value = seconds * 1000000000u + fraction * unit;
                if (!value) value = 100u; /* 0 is unknown */
            }
        }
    }
    error = name ? tux_by_name(process, directory, name, nofollow ? 0x100u : 0u, &found) : tux_by_descriptor(process, (int)(int32_t)directory, &found);
    if (error || !value) return error;
    if (name) {
        if (freebsd_path_at(process, directory, name, path, sizeof(path))) return 0;
        if (bsd_has_links(process)) {
            const bsd_link_entry *entry;
            error = bsd_resolve_links(process, path, nofollow ? BSD_NAME_KEEP : BSD_NAME_FOLLOW);
            if (error) return error;
            entry = bsd_link_at(process, path);
            if (entry && entry->kind == BSD_LINK_ALIAS) strcpy(path, entry->target);
            else if (entry && entry->kind != BSD_LINK_FILE) return 0; /* the link itself and a FIFO keep no time */
        }
        if (!freebsd_find(process, path, host, sizeof(host), &seconds) || !tux_on_host(process, path, host)) return 0;
    } else {
        linux_file *file = linux_fd(process, (int)(int32_t)directory);
        if (file == NULL || !file->host_path[0] || file->image_backed) return 0;
        snprintf(host, sizeof(host), "%s", file->host_path);
    }
    freebsd_flush(process, host, 0);
    return xxemul_host_file_modified(host, &value, 1) ? 0 : linux_error(LINUX_EACCES);
}

/* struct statfs, or statfs64 of the 32-bit systems */
static uint64_t tux_statfs(xxemul_linux_process *process, uint64_t address, int large)
{
    static const uint32_t field[] = {0xef53, 4096, 1u << 20, 1u << 19, 1u << 19, 1u << 20, 1u << 19}; /* type, block, blocks, free, available, files, free */
    uint8_t data[120];
    size_t length, i;
    memset(data, 0, sizeof(data));
    if (large) {
        length = 84u;
        linux_put_value(process, data, 0, field[0], 4);
        linux_put_value(process, data, 4, field[1], 4);
        for (i = 2; i < 7u; ++i) linux_put_value(process, data, i * 8u - 8u, field[i], 8);
        linux_put_value(process, data, 56, 255, 4);
        linux_put_value(process, data, 60, 4096, 4);
    } else {
        const unsigned width = process->is_64 ? 8u : 4u, name = 7u * width + 8u;
        length = process->is_64 ? 120u : 64u;
        for (i = 0; i < 7u; ++i) linux_put_value(process, data, i * width, field[i], width);
        linux_put_value(process, data, name, 255, width);
        linux_put_value(process, data, name + width, 4096, width);
    }
    return linux_guest_write(process, address, data, length) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t tux_statfs_of(xxemul_linux_process *process, int by_name, uint64_t which, uint64_t address, int large)
{
    tux_file found;
    const uint64_t error = by_name ? tux_by_name(process, TUX_HERE, which, 0, &found) : tux_by_descriptor(process, (int)(int32_t)which, &found);
    return error ? error : tux_statfs(process, address, large);
}

/* ---- files ----------------------------------------------------------------- */

#include "xxemul_linux_inotify.inc"

static uint64_t tux_open(xxemul_linux_process *process, uint64_t directory, uint64_t address, uint64_t flags)
{
    const int arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    char path[1024], host[1100];
    uint64_t result, plain = flags & 3u, moved = address;
    linux_file *file;
    if (!linux_guest_string(process, address, path, sizeof(path))) return linux_error(LINUX_EFAULT);
    if (!strcmp(path, "/dev/ptmx") || !strncmp(path, "/dev/pts/", 9))
        return bsd_pty_open(process, path, (flags & 0x800u) != 0, (flags & 0x80000u) != 0);
    if (flags & UINT64_C(0x400000)) { /* TMPFILE */
        if (arm && (flags & 0x4000u)) flags |= 0x10000u; /* what linux_open knows for ARM64 */
        result = linux_open(process, path, flags, 0);
    } else if (linux_proc_path(path)) {
        result = linux_open(process, path, flags, 0);
    } else if (!strncmp(path, "/dev/", 5) && (!strcmp(path + 5, "zero") || !strcmp(path + 5, "random") || !strcmp(path + 5, "urandom"))) {
        result = linux_open(process, "", 0, 1);
        file = linux_fd(process, (int)result);
        if (file != NULL) file->discard = path[5] == 'z' ? 2 : 3;
    } else {
        if (!strncmp(path, "/proc/self/fd/", 14) && path[14] >= '0' && path[14] <= '9') moved = address + 6u; /* as /dev/fd: see below */
        if (plain == 3u) plain = 2u;
        if (flags & 0x40u) plain |= 0x200u;                   /* CREAT */
        if (flags & 0x80u) plain |= 0x800u;                   /* EXCL */
        if (flags & 0x200u) plain |= 0x400u;                  /* TRUNC */
        if (flags & 0x400u) plain |= 8u;                      /* APPEND */
        if (flags & 0x800u) plain |= 4u;                      /* NONBLOCK */
        if (flags & (arm ? 0x8000u : 0x20000u)) plain |= 0x100u; /* NOFOLLOW */
        if (flags & (arm ? 0x4000u : 0x10000u)) plain |= 0x20000u; /* DIRECTORY */
        if (moved != address) result = linux_dup(process, atoi(path + 14), -1, 0, 0);
        else {
            result = bsd_open_terminal(process, address);
            result = result ? result - 1u : freebsd_open(process, directory, address, plain, 0);
            file = result < LINUX_MAX_FDS ? linux_fd(process, (int)result) : NULL;
            if (file != NULL && !file->directory && !file->discard && !file->guest_path[0] && !freebsd_path_at(process, directory, address, host, sizeof(host)) &&
                !freebsd_full_path(process, NULL, host, file->guest_path, sizeof(file->guest_path))) file->guest_path[0] = '\0'; /* for /proc/self/fd */
            if (file && file->guest_path[0]) tux_notify(process, file->guest_path, 0x20u | (file->directory ? 0x40000000u : 0), 0);
        }
    }
    if (result < LINUX_MAX_FDS) process->fd_cloexec[result] = (flags & 0x80000u) != 0;
    return result;
}

static uint64_t tux_fcntl(xxemul_linux_process *process, int fd, uint64_t command, uint64_t argument, int large)
{
    linux_file *file = linux_fd(process, fd);
    uint64_t value;
    if (file == NULL && linux_stdio(process, fd) < 0) return linux_error(LINUX_EBADF);
    switch ((uint32_t)command) {
        case 0: return freebsd_fcntl(process, fd, 0, argument);
        case 1030: return freebsd_fcntl(process, fd, 17, argument);
        case 1: case 2: return freebsd_fcntl(process, fd, command, argument);
        case 3:
            if (file == NULL) return 2u;
            value = linux_fcntl(process, fd, 3, 0) & ~UINT64_C(3);
            return value | ((file->status & 3u) ^ 2u) | (file->status & 4u ? 0x800u : 0u) | (file->status & 8u ? 0x400u : 0u);
        case 4:
            if (file == NULL) return 0;
            file->status = (file->status & 3u) | (argument & 0x800u ? 4u : 0u) | (argument & 0x400u ? 8u : 0u);
            return linux_fcntl(process, fd, 4, argument);
        case 5: return linux_guest_store(process, argument, 2u, 2u) ? 0 : linux_error(LINUX_EFAULT); /* GETLK: F_UNLCK */
        case 6: case 7: return 0;
        case 12: if (large) return linux_guest_store(process, argument, 2u, 2u) ? 0 : linux_error(LINUX_EFAULT); return linux_error(LINUX_EINVAL);
        case 13: case 14: return large ? 0 : linux_error(LINUX_EINVAL);
        case 1031: case 1032: return file != NULL && file->pipe > 1 ? BSD_PIPE_ROOM : linux_error(LINUX_EBADF);
        default: return linux_fcntl(process, fd, command, argument);
    }
}

static uint64_t tux_ioctl(xxemul_linux_process *process, int fd, uint64_t request, uint64_t argument)
{
    linux_file *file = linux_fd(process, fd);
    uint64_t value;
    if (file && BSD_LOCAL_FILE(file) && request != 0x5421u && request != 0x5450u && request != 0x5451u)
        return bsd_local_ioctl(process, file, (uint32_t)request, argument);
    switch ((uint32_t)request) {
        case 0x540Fu: case 0x5410u: case 0x5429u: /* TIOCGPGRP, TIOCSPGRP, TIOCGSID */
            if (file == NULL && linux_stdio(process, fd) < 0) return linux_error(LINUX_EBADF);
            if (file != NULL || !xxemul_console_interactive(process->emulator)) return linux_error(LINUX_ENOTTY);
            if ((uint32_t)request == 0x5429u) return linux_guest_store(process, argument, 4u, process->session) ? 0 : linux_error(LINUX_EFAULT);
            if ((uint32_t)request == 0x5410u) {
                value = bsd_background(process, BSD_SIGTTOU(process)); /* TTOU */
                if (value || process->console_blocked) return value;
            }
            return bsd_foreground(process, (uint32_t)request == 0x5410u, argument);
        case 0x541Bu: /* FIONREAD */
            if (file == NULL || !file->open || file->comm_port >= 0 || file->net_sock >= 0) break;
            if (file->kind == TUX_INOTIFY) value = file->size - sizeof(tux_inotify);
            else if (file->kind >= TUX_EVENTFD) return linux_error(LINUX_ENOTTY);
            else if (file->pipe > 1 && !bsd_pipe_ready(process, file, 0, &value)) value = 0;
            else if (file->pipe <= 1) value = file->offset < file->size ? file->size - file->offset : 0u;
            return linux_guest_store(process, argument, 4u, value) ? 0 : linux_error(LINUX_EFAULT);
        case 0x5421u: /* FIONBIO */
            if (file == NULL) break;
            if (!linux_guest_value(process, argument, 4u, &value)) return linux_error(LINUX_EFAULT);
            file->status = (file->status & ~4u) | (value ? 4u : 0u);
            return 0;
        case 0x5450u: case 0x5451u: /* FIONCLEX, FIOCLEX */
            if (file == NULL && linux_stdio(process, fd) < 0) return linux_error(LINUX_EBADF);
            process->fd_cloexec[fd] = (uint32_t)request == 0x5451u;
            return 0;
        default: break;
    }
    return linux_ioctl(process, fd, request, argument);
}

static uint64_t tux_readlink(xxemul_linux_process *process, uint64_t directory, uint64_t name, uint64_t output, uint64_t capacity)
{
    char path[1100], text[1200], host[1100];
    uint64_t error = freebsd_path_at(process, directory, name, path, sizeof(path)), size;
    size_t length;
    if (error) return error;
    if (!strcmp(path, "/proc/self/exe")) snprintf(text, sizeof(text), "%s", process->self_path);
    else if (!strcmp(path, "/proc/self/cwd")) (void)bsd_folder(process, text);
    else if (!strncmp(path, "/proc/self/fd/", 14) && path[14] >= '0' && path[14] <= '9') {
        const int fd = atoi(path + 14);
        const linux_file *file = linux_fd(process, fd);
        if (linux_stdio(process, fd) >= 0) snprintf(text, sizeof(text), xxemul_console_interactive(process->emulator) ? "/dev/tty" : "pipe:[%d]", 4 + linux_stdio(process, fd));
        else if (file == NULL) return linux_error(LINUX_ENOENT);
        else if (file->guest_path[0] && !file->pipe && file->net_sock < 0 && !file->discard) {
            if (!strncmp(file->guest_path, "//w", 3)) snprintf(text, sizeof(text), "%s%s", BSD_WORKDIR, file->guest_path + 3);
            else snprintf(text, sizeof(text), "%s", file->guest_path);
        } else if (file->discard) snprintf(text, sizeof(text), "%s", file->discard == 1 ? "/dev/null" : file->discard == 2 ? "/dev/zero" : "/dev/urandom");
        else snprintf(text, sizeof(text), "%s:[%d]", file->pipe ? "pipe" : file->net_sock >= 0 ? "socket" : "file", 8 + process->fd_table[fd]);
    } else {
        const bsd_link_entry *entry;
        error = bsd_resolve_links(process, path, 0);
        if (error) return error;
        entry = bsd_link_at(process, path);
        if (!entry) return linux_error(freebsd_find(process, path, host, sizeof(host), &size) ? LINUX_EINVAL : LINUX_ENOENT);
        if (entry->kind != BSD_LINK_SYMLINK) return linux_error(LINUX_EINVAL);
        strcpy(text, entry->target);
    }
    length = strlen(text);
    if ((int64_t)capacity <= 0) return linux_error(LINUX_EINVAL);
    if (capacity < length) length = (size_t)capacity;
    return linux_guest_write(process, output, text, length) ? length : linux_error(LINUX_EFAULT);
}

static uint64_t tux_pipe(xxemul_linux_process *process, uint64_t address, uint64_t flags)
{
    uint64_t reader, writer;
    if (flags & ~UINT64_C(0x84800)) return linux_error(LINUX_EINVAL);
    reader = bsd_pipe(process, (flags & 0x80000u) | (flags & 0x800u ? 4u : 0u), &writer);
    if (reader > UINT32_MAX) return reader;
    if (linux_guest_store(process, address, 4u, reader) && linux_guest_store(process, address + 4u, 4u, writer)) return 0;
    (void)linux_close(process, (int)reader);
    (void)linux_close(process, (int)writer);
    return linux_error(LINUX_EFAULT);
}

static uint64_t tux_seek(xxemul_linux_process *process, int fd, int64_t position, uint64_t from)
{
    if (linux_stdio(process, fd) >= 0) return linux_error(29); /* ESPIPE */
    return linux_lseek(process, fd, position, from);
}

static uint64_t tux_truncate(xxemul_linux_process *process, uint64_t name, uint64_t size)
{
    tux_file found;
    uint64_t fd, result;
    if (!tux_by_name(process, TUX_HERE, name, 0, &found) && (found.mode & 0170000u) == 0010000u) return linux_error(LINUX_EINVAL); /* a FIFO: opening it would wait */
    fd = tux_open(process, TUX_HERE, name, 1);
    if (fd >= LINUX_MAX_FDS) return fd;
    result = netbsd_truncate(process, (int)fd, size);
    (void)linux_close(process, (int)fd);
    return result;
}

/* ---- memory ---------------------------------------------------------------- */

static uint64_t tux_mmap(xxemul_linux_process *process, uint64_t address, uint64_t length, uint64_t flags, uint64_t fd, uint64_t offset)
{
    uint64_t call[5];
    if (offset & (LINUX_PAGE - 1u)) return linux_error(LINUX_EINVAL);
    if (flags & UINT64_C(0x100000)) { /* FIXED_NOREPLACE */
        if (length > LINUX_MAX_MAP || address > UINT64_MAX - length || !openbsd_range_free(process, address, linux_align_up(length, LINUX_PAGE))) return linux_error(17);
        flags |= 0x10u;
    }
    if ((flags & 0x10u) && (flags & 3u) != 1u && length && address && !(address & (LINUX_PAGE - 1u)) && linux_find_map(process, address) != NULL) {
        /* over a mapping that is there: the linker does that with the parts of a library */
        call[0] = address;
        call[1] = length;
        call[2] = 0;
        call[3] = 0x12u | (flags & 0x20u ? 0x1000u : 0u);
        call[4] = flags & 0x20u ? UINT32_MAX : fd;
        return freebsd_mmap(process, call, flags & 0x20u ? 0u : offset);
    }
    return linux_mmap(process, address, length, flags, (int)(int32_t)fd, offset);
}

static uint64_t tux_mremap(xxemul_linux_process *process, uint64_t address, uint64_t before, uint64_t after, uint64_t flags)
{
    const linux_map *map = linux_find_map(process, address);
    uint64_t result, at, end;
    uint8_t part[4096];
    if ((address & (LINUX_PAGE - 1u)) || !after || (flags & ~UINT64_C(3)) || before > LINUX_MAX_MAP || after > LINUX_MAX_MAP) return linux_error(LINUX_EINVAL);
    if (map == NULL) return linux_error(LINUX_EFAULT);
    if (map->shared || map->common || !before || (flags & 2u)) return linux_error(LINUX_EINVAL);
    before = linux_align_up(before, LINUX_PAGE);
    after = linux_align_up(after, LINUX_PAGE);
    if (after <= before) {
        if (after < before) (void)openbsd_munmap(process, address + after, before - after);
        return address;
    }
    if (!(flags & 1u)) return linux_error(LINUX_ENOMEM);
    result = linux_mmap(process, 0, after, 0x22u, -1, 0);
    if (result >= (uint64_t)-(int64_t)4095) return result;
    for (at = 0, end = before; at < end; at += sizeof(part))
        if (!linux_guest_read(process, address + at, part, sizeof(part)) || !linux_guest_write(process, result + at, part, sizeof(part))) {
            (void)linux_munmap(process, result, after);
            return linux_error(LINUX_EFAULT);
        }
    (void)openbsd_munmap(process, address, before);
    return result;
}

/* ---- signals ---------------------------------------------------------------- */

/* Linux sigset_t is an array of native words. On a big-endian
 * 32-bit guest the low word is stored before the high word. */
static uint64_t tux_mask_words(const xxemul_linux_process *process, uint64_t value)
{
    return !process->is_64 && process->big_endian ? value << 32 | value >> 32 : value;
}

static int tux_read_mask(xxemul_linux_process *process, uint64_t address, uint64_t *value)
{
    if (!linux_guest_value(process, address, 8u, value)) return 0;
    *value = tux_mask_words(process, *value);
    return 1;
}

static unsigned tux_mask_size(const xxemul_linux_process *process)
{
    return TUX_MIPS(process) ? 16u : 8u;
}

/* Linux/RISC-V and Linux/MIPS provide a kernel return trampoline instead
 * of the user restorer slot. On MIPS, flags precede the handler and the
 * mask spans 128 bits. The shared scheduler queues signals 1 through 63. */
static uint64_t tux_sigaction(xxemul_linux_process *process, const uint64_t *args)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const int mips = TUX_MIPS(process);
    const int restorer = !mips && process->emulator->arch != XXEMUL_ARCH_RISCV;
    const unsigned handler_at = mips ? width : 0u, flags_at = mips ? 0u : width;
    const unsigned mask_at = restorer ? 3u * width : 2u * width;
    const unsigned size = mask_at + tux_mask_size(process);
    const uint64_t sig = (uint32_t)args[0];
    uint8_t fresh[32], old[32] = {0};
    struct linux_sigaction *action;
    unsigned i;
    if (sig < 1u || sig > 64u || (args[1] && (sig == 9u || sig == BSD_SIGSTOP(process)))) return linux_error(LINUX_EINVAL);
    if (args[1] && !linux_guest_read(process, args[1], fresh, size)) return linux_error(LINUX_EFAULT);
    if (sig >= LINUX_NSIG) return !args[2] || linux_guest_write(process, args[2], old, size) ? 0 : linux_error(LINUX_EFAULT);
    action = &process->sigaction_table[sig];
    if (args[2]) {
        linux_put_value(process, old, handler_at, action->handler, width);
        linux_put_value(process, old, flags_at, action->flags, mips ? 4u : width);
        if (restorer) linux_put_value(process, old, 2u * width, action->restorer, width);
        linux_put_value(process, old, mask_at, tux_mask_words(process, action->mask), 8);
        if (mips) linux_put_value(process, old, mask_at + 8u, action->mask_high, 8);
        if (!linux_guest_write(process, args[2], old, size)) return linux_error(LINUX_EFAULT);
    }
    if (!args[1]) return 0;
    action->handler = linux_load_value(process, fresh + handler_at, width);
    action->flags = linux_load_value(process, fresh + flags_at, mips ? 4u : width);
    action->restorer = restorer ? linux_load_value(process, fresh + 2u * width, width) : 0;
    action->mask = tux_mask_words(process, linux_load_value(process, fresh + mask_at, 8)) & ~TUX_NEVER(process);
    if (mips) action->mask_high = linux_load_value(process, fresh + mask_at + 8u, 8);
    if (action->handler == 1u || (action->handler == 0u && bsd_signal_harmless(process, sig))) { /* what waited is gone */
        for (i = 0; i < BSD_MAX_THREADS; ++i) process->threads[i].pending &= ~(UINT64_C(1) << sig);
        process->bsd_pending &= ~(UINT64_C(1) << sig);
    }
    return 0;
}

static uint64_t tux_sigprocmask(xxemul_linux_process *process, const uint64_t *args)
{
    freebsd_thread *self = freebsd_self(process);
    const int mips = TUX_MIPS(process);
    const uint64_t before = self->sigmask, high = mips ? self->mips_sigmask_high : 0;
    const unsigned how = (uint32_t)args[0] - (unsigned)mips;
    uint64_t set = 0, upper = 0;
    if (args[3] != tux_mask_size(process)) return linux_error(LINUX_EINVAL);
    if (args[1]) {
        if (!tux_read_mask(process, args[1], &set) || (mips && !linux_guest_value(process, args[1] + 8u, 8u, &upper))) return linux_error(LINUX_EFAULT);
        set &= ~TUX_NEVER(process);
        if (how == 0u) set |= before, upper |= high;
        else if (how == 1u) set = before & ~set, upper = high & ~upper;
        else if (how != 2u) return linux_error(LINUX_EINVAL);
    }
    if (args[2] && (!linux_guest_store(process, args[2], 8u, tux_mask_words(process, before)) ||
                    (mips && !linux_guest_store(process, args[2] + 8u, 8u, high)))) return linux_error(LINUX_EFAULT);
    if (args[1]) {
        self->sigmask = set;
        if (mips) self->mips_sigmask_high = upper;
    }
    return 0;
}

/* siginfo_t as far as it is known: a fault has an address, the others a sender. */
static void tux_put_info(const xxemul_linux_process *process, uint8_t *data, unsigned sig, unsigned code, uint64_t fault)
{
    const unsigned width = process->is_64 ? 8u : 4u, at = process->is_64 ? 16u : 12u;
    linux_put_value(process, data, 0, sig, 4);
    if (code != 0x10007u && code) {
        linux_put_value(process, data, TUX_MIPS(process) ? 4u : 8u, code, 4);
        linux_put_value(process, data, at, fault, width);
        return;
    }
    linux_put_value(process, data, at, process->pid, 4); /* SI_USER */
    linux_put_value(process, data, at + 4u, 1000, 4);
}

static uint64_t tux_sigwait(xxemul_linux_process *process, const uint64_t *args)
{
    freebsd_thread *self = freebsd_self(process);
    uint64_t set, deadline, found, error;
    unsigned sig;
    if (args[3] != tux_mask_size(process)) return linux_error(LINUX_EINVAL);
    if (!tux_read_mask(process, args[0], &set)) return linux_error(LINUX_EFAULT);
    error = netbsd_deadline(process, args[2], 0, 0, &deadline);
    if (error) return error;
    (void)netbsd_wait_again(process, &deadline);
    set = (set & ~TUX_NEVER(process)) << 1;
    found = (self->pending | process->bsd_pending) & set;
    if (found) {
        uint8_t info[128] = {0};
        for (sig = 1; !(found >> sig & 1u); ++sig) {}
        if (self->pending >> sig & 1u) self->pending &= ~(UINT64_C(1) << sig);
        else process->bsd_pending &= ~(UINT64_C(1) << sig);
        tux_put_info(process, info, sig, 0, 0);
        if (args[1] && !linux_guest_write(process, args[1], info, sizeof(info))) return linux_error(LINUX_EFAULT);
        return sig;
    }
    if (deadline <= freebsd_now(process)) return linux_error(BSD_EAGAIN);
    self->sigwait = set;
    self->final_deadline = deadline;
    return freebsd_wait(process, BSD_SLEEP_CHANNEL, deadline, BSD_EAGAIN, 1);
}

static uint64_t tux_stack_pointer(const xxemul_linux_process *process)
{
    const xxemul *e = process->emulator;
    if (TUX_MIPS(process)) return process->is_64 ? e->mips64.gpr[29] : e->mips.gpr[29];
    if (e->arch == XXEMUL_ARCH_RISCV) return process->is_64 ? e->riscv.x[2] : (uint32_t)e->riscv.x[2];
    const uint64_t sp = e->arch == XXEMUL_ARCH_ARM ? e->arm.sp :
                        e->arch == XXEMUL_ARCH_PPC ? e->ppc.gpr[1] : e->x86.gpr[XXEMUL_X86_RSP];
    return process->is_64 ? sp : (uint32_t)sp;
}

static uint64_t tux_sigaltstack(xxemul_linux_process *process, uint64_t fresh, uint64_t old)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const unsigned size_at = TUX_MIPS(process) ? width : 2u * width;
    const unsigned flags_at = TUX_MIPS(process) ? 2u * width : width;
    freebsd_thread *self = freebsd_self(process);
    const uint64_t sp = tux_stack_pointer(process);
    const int used = self->alt_size && sp > self->alt_stack && sp - self->alt_stack <= self->alt_size;
    uint64_t base = 0, flags = 0, size = 0;
    if (fresh && (!linux_guest_value(process, fresh, width, &base) || !linux_guest_value(process, fresh + flags_at, 4u, &flags) || !linux_guest_value(process, fresh + size_at, width, &size)))
        return linux_error(LINUX_EFAULT);
    if (old && (!linux_guest_store(process, old, width, self->alt_stack) || !linux_guest_store(process, old + flags_at, 4u, used ? 1u : self->alt_size ? 0u : 2u) ||
                !linux_guest_store(process, old + size_at, width, self->alt_size))) return linux_error(LINUX_EFAULT);
    if (!fresh) return 0;
    if (used) return linux_error(LINUX_EPERM);
    if (!(flags & 2u) && size < (process->emulator->arch == XXEMUL_ARCH_PPC ? 4096u : 2048u)) return linux_error(LINUX_ENOMEM); /* MINSIGSTKSZ */
    self->alt_stack = flags & 2u ? 0 : base;
    self->alt_size = flags & 2u ? 0 : size;
    return 0;
}

/* The registers in the order of struct sigcontext: x86-64 from its start, i386 from the fifth word on. */
static const uint8_t tux_registers64[16] = {XXEMUL_X86_R8, XXEMUL_X86_R9, XXEMUL_X86_R10, XXEMUL_X86_R11, XXEMUL_X86_R12, XXEMUL_X86_R13, XXEMUL_X86_R14, XXEMUL_X86_R15,
                                            XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RBP, XXEMUL_X86_RBX, XXEMUL_X86_RDX, XXEMUL_X86_RAX, XXEMUL_X86_RCX, XXEMUL_X86_RSP};
static const uint8_t tux_registers32[8] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RBP, XXEMUL_X86_RSP, XXEMUL_X86_RBX, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_RAX};
static const uint8_t tux_segments32[4] = {XXEMUL_X86_GS, XXEMUL_X86_FS, XXEMUL_X86_ES, XXEMUL_X86_DS};

/* Where the parts of a frame lie, from the stack pointer of the handler. */
#if XXEMUL_ENABLE_X86
#include "xxemul_linux_avx.inc"
#endif

typedef struct tux_frame {
    unsigned size, info, context, machine, mask, fpu, code; /* 0: not there */
} tux_frame;

#include "xxemul_linux_ppc.inc"
#include "xxemul_linux_riscv.inc"
#include "xxemul_linux_mips.inc"

static tux_frame tux_frame_of(const xxemul_linux_process *process, int with_info)
{
    static const tux_frame amd64 = {960, 312, 8, 48, 304, 448, 0};              /* return address, ucontext, siginfo, FXSAVE */
    static const tux_frame i386_info = {1024, 16, 144, 164, 252, 272, 260};     /* return address, 3 arguments, siginfo, ucontext, code, FPU */
    static const tux_frame i386 = {1392, 0, 0, 8, 720, 736, 724};                 /* return address, argument, sigcontext, second word of the mask, code, FPU */
    static const tux_frame arm64 = {4720, 0, 128, 304, 168, 592, 4688};         /* siginfo, ucontext with the FPSIMD record, code */
    static const tux_frame arm_info = {880, 0, 128, 148, 232, 360, 872};        /* siginfo, ucontext, VFP, code */
    static const tux_frame arm = {752, 0, 0, 20, 104, 232, 744};                /* ucontext, VFP, code */
    if (TUX_MIPS(process)) return tux_mips_frame(process->is_64);
    if (process->emulator->arch == XXEMUL_ARCH_RISCV) return tux_riscv_frame(process->is_64);
    if (process->emulator->arch == XXEMUL_ARCH_PPC) return tux_ppc_frame(process->is_64);
    if (process->emulator->arch == XXEMUL_ARCH_ARM) return process->is_64 ? arm64 : with_info ? arm_info : arm;
    return process->is_64 ? amd64 : with_info ? i386_info : i386;
}

static void tux_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault)
{
    xxemul *e = process->emulator;
    freebsd_thread *self = freebsd_self(process);
    struct linux_sigaction *action = &process->sigaction_table[sig];
    const int wide = process->is_64, arm = e->arch == XXEMUL_ARCH_ARM, x86 = e->arch == XXEMUL_ARCH_X86;
    const int with_info = wide || (!x86 && !arm) || (action->flags & 4u); /* SA_SIGINFO */
    const int simd_fault = sig == 8u && code >= 3u && code <= 7u;
    const uint64_t handler = action->handler, flags = action->flags, sp = tux_stack_pointer(process);
    const uint64_t mask = self->mask_saved ? self->saved_mask : self->sigmask;
    const int alternate = (flags & 0x08000000u) && self->alt_size && (sp <= self->alt_stack || sp - self->alt_stack > self->alt_size); /* SA_ONSTACK */
    tux_frame f = tux_frame_of(process, with_info);
    const unsigned red_zone = e->arch == XXEMUL_ARCH_PPC ? 288u : wide && x86 ? 128u : 0u;
    if (x86) f.size += 384u;
    uint64_t base = (alternate ? self->alt_stack + self->alt_size : sp - red_zone) - f.size, returns = flags & 0x04000000u ? action->restorer : 0u;
    uint8_t data[4720];
    unsigned i;
    memset(data, 0, sizeof(data));
    base &= arm && !wide ? ~UINT64_C(7) : ~UINT64_C(15);
    if (x86) base -= wide ? 8u : 4u; /* as after a call */
    if (!wide) base = (uint32_t)base;
    if (x86) f.fpu += (0u - (unsigned)(base + f.fpu + (wide ? 0u : 112u))) & 63u;
    if (with_info) {
        const unsigned width = wide ? 8u : 4u;
        tux_put_info(process, data + f.info, sig, code, fault);
        linux_put_value(process, data, f.context + 2u * width, self->alt_stack, width); /* uc_stack */
        linux_put_value(process, data, f.context + (TUX_MIPS(process) ? 4u : 3u) * width, self->alt_size ? 0u : 2u, 4);
        linux_put_value(process, data, f.context + (TUX_MIPS(process) ? 3u : 4u) * width, self->alt_size, width);
    }
    if (with_info || arm) linux_put_value(process, data, f.mask, tux_mask_words(process, mask), 8);
    if (TUX_MIPS(process)) {
        tux_mips_save(process, data, f, resume);
    } else if (e->arch == XXEMUL_ARCH_RISCV) {
        tux_riscv_save(process, data, f, resume);
    } else if (e->arch == XXEMUL_ARCH_PPC) {
        tux_ppc_save(process, data, f, base, resume, sig);
    } else if (arm && wide) {
        linux_put_value(process, data, f.machine, code == 0x10007u ? 0u : fault, 8);
        for (i = 0; i < 31u; ++i) linux_put_value(process, data, f.machine + 8u + i * 8u, e->arm.gpr[i], 8);
        linux_put_value(process, data, f.machine + 256u, sp, 8);
        linux_put_value(process, data, f.machine + 264u, resume, 8);
        linux_put_value(process, data, f.machine + 272u, e->arm.pstate, 8);
        linux_put_value(process, data, f.fpu, UINT32_C(0x46508001), 4); /* FPSIMD_MAGIC */
        linux_put_value(process, data, f.fpu + 4u, 528, 4);
        linux_put_value(process, data, f.fpu + 8u, e->arm.fpsr, 4);
        linux_put_value(process, data, f.fpu + 12u, e->arm.fpcr, 4);
        memcpy(data + f.fpu + 16u, e->arm.v, 512u);
        linux_put_value(process, data, f.code, UINT32_C(0xd2801168), 4); /* mov x8,#139; svc #0 */
        linux_put_value(process, data, f.code + 4u, UINT32_C(0xd4000001), 4);
        linux_put_value(process, data, f.code + 16u, e->arm.gpr[29], 8); /* a frame record */
        linux_put_value(process, data, f.code + 24u, e->arm.gpr[30], 8);
    } else if (arm) {
        linux_put_value(process, data, f.machine + 0u, code == 0x10007u ? 0u : 14u, 4);
        for (i = 0; i < 13u; ++i) linux_put_value(process, data, f.machine + 12u + i * 4u, e->arm.gpr[i], 4);
        linux_put_value(process, data, f.machine + 64u, sp, 4);
        linux_put_value(process, data, f.machine + 68u, e->arm.gpr[14], 4);
        linux_put_value(process, data, f.machine + 72u, resume, 4);
        linux_put_value(process, data, f.machine + 76u, e->arm.pstate, 4);
        linux_put_value(process, data, f.machine + 80u, code == 0x10007u ? 0u : fault, 4);
        linux_put_value(process, data, f.fpu, UINT32_C(0x56465001), 4); /* VFP_MAGIC */
        linux_put_value(process, data, f.fpu + 4u, 288, 4);
        memcpy(data + f.fpu + 8u, e->arm.v, 256u);
        linux_put_value(process, data, f.fpu + 264u, (e->arm.fpsr & UINT32_C(0xf800009f)) | (e->arm.fpcr & UINT32_C(0x07f79f00)), 4);
        linux_put_value(process, data, f.code, with_info ? UINT32_C(0xe3a070ad) : UINT32_C(0xe3a07077), 4); /* mov r7,#173 or #119; svc #0 */
        linux_put_value(process, data, f.code + 4u, UINT32_C(0xef000000), 4);
    } else if (wide) {
        linux_put_value(process, data, 0, returns, 8);
        for (i = 0; i < 16u; ++i) linux_put_value(process, data, f.machine + i * 8u, e->x86.gpr[tux_registers64[i]], 8);
        linux_put_value(process, data, f.machine + 128u, resume, 8);
        linux_put_value(process, data, f.machine + 136u, e->x86.flags, 8);
        linux_put_value(process, data, f.machine + 144u, 0x33u, 2);
        linux_put_value(process, data, f.machine + 150u, 0x2bu, 2);
        linux_put_value(process, data, f.machine + 152u, code == 0x10007u || simd_fault ? 0u : 4u, 8);
        linux_put_value(process, data, f.machine + 160u, simd_fault ? 19u : code == 0x10007u ? 0u : 14u, 8);
        linux_put_value(process, data, f.machine + 176u, code == 0x10007u || simd_fault ? 0u : fault, 8);
        linux_put_value(process, data, f.machine + 184u, base + f.fpu, 8);
        (void)xxemul_get_x86_fxsave(e, data + f.fpu);
#if XXEMUL_ENABLE_X86
        tux_avx_save(process, data + f.fpu, 0u);
        linux_put_value(process, data, f.context, 1u, 8u);
#endif
    } else {
        static const uint8_t code_info[] = {0xb8, 0xad, 0, 0, 0, 0xcd, 0x80, 0}, code_plain[] = {0x58, 0xb8, 0x77, 0, 0, 0, 0xcd, 0x80}; /* mov $173,%eax; int $0x80 */
        if (!returns) returns = base + f.code;
        linux_put_value(process, data, 0, returns, 4);
        linux_put_value(process, data, 4, sig, 4);
        if (with_info) {
            linux_put_value(process, data, 8, base + f.info, 4);
            linux_put_value(process, data, 12, base + f.context, 4);
        } else linux_put_value(process, data, f.mask, mask >> 32, 4);
        for (i = 0; i < 4u; ++i) linux_put_value(process, data, f.machine + i * 4u, e->x86.segment[tux_segments32[i]], 4);
        for (i = 0; i < 8u; ++i) linux_put_value(process, data, f.machine + 16u + i * 4u, e->x86.gpr[tux_registers32[i]], 4);
        linux_put_value(process, data, f.machine + 48u, simd_fault ? 19u : code == 0x10007u ? 0u : 14u, 4);
        linux_put_value(process, data, f.machine + 52u, code == 0x10007u || simd_fault ? 0u : 4u, 4);
        linux_put_value(process, data, f.machine + 56u, resume, 4);
        linux_put_value(process, data, f.machine + 60u, e->x86.segment[XXEMUL_X86_CS], 4);
        linux_put_value(process, data, f.machine + 64u, e->x86.flags, 4);
        linux_put_value(process, data, f.machine + 68u, sp, 4);
        linux_put_value(process, data, f.machine + 72u, e->x86.segment[XXEMUL_X86_SS], 4);
        linux_put_value(process, data, f.machine + 76u, base + f.fpu, 4);
        linux_put_value(process, data, f.machine + 80u, mask, 4);
        linux_put_value(process, data, f.machine + 84u, code == 0x10007u || simd_fault ? 0u : fault, 4);
        memcpy(data + f.code, with_info ? code_info : code_plain, 8u);
        (void)xxemul_get_x86_fxsave(e, data + f.fpu + 112u);
#if XXEMUL_ENABLE_X86
        tux_avx_save(process, data + f.fpu + 112u, 112u);
        if (with_info) linux_put_value(process, data, f.context, 1u, 4u);
#endif
    }
    if (!linux_guest_write(process, base, data, f.size)) {
        bsd_signal_end(process, 11u); /* no stack for it */
        return;
    }
    process->console_blocked = 0; /* the call is over, or made again after the handler */
    self->mask_saved = 0;
    self->retrying = 0;
    self->sigmask |= action->mask;
    if (!(flags & UINT64_C(0x40000000))) self->sigmask |= UINT64_C(1) << (sig - 1u); /* SA_NODEFER */
    if (flags & UINT64_C(0x80000000)) action->handler = 0;                           /* SA_RESETHAND */
    if (TUX_MIPS(process)) {
        self->mips_sigmask_high |= action->mask_high;
        tux_mips_enter(process, f, base, sig, handler);
        return;
    }
    if (e->arch == XXEMUL_ARCH_RISCV) {
        e->riscv.x[1] = tux_riscv_register(wide, linux_sigreturn_trampoline(process));
        e->riscv.x[2] = tux_riscv_register(wide, base);
        e->riscv.x[10] = sig;
        e->riscv.x[11] = tux_riscv_register(wide, base + f.info);
        e->riscv.x[12] = tux_riscv_register(wide, base + f.context);
        e->riscv.pc = handler;
        e->riscv.reservation_size = 0;
        return;
    }
    if (e->arch == XXEMUL_ARCH_PPC) {
        e->ppc.gpr[1] = base;
        e->ppc.gpr[3] = sig;
        e->ppc.gpr[4] = base + f.info;
        e->ppc.gpr[5] = base + f.context;
        e->ppc.gpr[12] = handler; /* ELFv2 global entry */
        e->ppc.lr = returns ? returns : base + f.code;
        e->ppc.pc = handler;
        e->mips64_reservation_valid = 0;
        return;
    }
    if (arm) {
        e->arm.gpr[0] = sig;
        if (with_info) {
            e->arm.gpr[1] = base + f.info;
            e->arm.gpr[2] = base + f.context;
        }
        if (wide) e->arm.gpr[29] = base + f.code + 16u;
        e->arm.gpr[wide ? 30 : 14] = returns ? returns : base + f.code;
        e->arm.sp = base;
        e->arm.pc = wide ? handler : handler & ~UINT64_C(1);
        if (!wide) {
            e->mode = (handler & 1u) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            e->arm.pstate = (e->arm.pstate & ~UINT32_C(0x0600fc20)) | ((handler & 1u) ? UINT32_C(0x20) : 0u); /* not inside an IT block */
        }
        e->arm_exclusive_size = 0u;
        return;
    }
    e->x86.gpr[XXEMUL_X86_RSP] = base;
    e->x86.gpr[XXEMUL_X86_RAX] = wide ? 0u : sig;
    if (wide) {
        e->x86.gpr[XXEMUL_X86_RDI] = sig;
        e->x86.gpr[XXEMUL_X86_RSI] = base + f.info;
        e->x86.gpr[XXEMUL_X86_RDX] = base + f.context;
    } else {
        e->x86.gpr[XXEMUL_X86_RDX] = with_info ? base + f.info : 0u;
        e->x86.gpr[XXEMUL_X86_RCX] = with_info ? base + f.context : 0u;
    }
    e->x86.flags &= ~UINT64_C(0x400); /* DF */
    e->x86.ip = handler;
    e->dos_context_transfer = 1u;
}

/* sigreturn and rt_sigreturn: the stack pointer tells where the frame is. */
static uint64_t tux_sigreturn(xxemul_linux_process *process, int with_info)
{
    xxemul *e = process->emulator;
    const int wide = process->is_64, arm = e->arch == XXEMUL_ARCH_ARM;
    const tux_frame f = tux_frame_of(process, with_info);
    const uint64_t base = tux_stack_pointer(process) - (e->arch != XXEMUL_ARCH_X86 ? 0u : wide ? 8u : with_info ? 4u : 8u);
    uint64_t mask, state;
    uint8_t data[4720];
    unsigned i;
    if (!linux_guest_read(process, base, data, f.size)) {
        bsd_signal_end(process, 11u);
        return 0;
    }
    if (with_info || e->arch != XXEMUL_ARCH_X86) mask = tux_mask_words(process, linux_load_value(process, data + f.mask, 8));
    else mask = linux_load_value(process, data + f.machine + 80u, 4) | linux_load_value(process, data + f.mask, 4) << 32;
    if (TUX_MIPS(process)) {
        tux_mips_restore(process, data, f);
    } else if (e->arch == XXEMUL_ARCH_RISCV) {
        tux_riscv_restore(process, data, f);
    } else if (e->arch == XXEMUL_ARCH_PPC) {
        tux_ppc_restore(process, data, f);
    } else if (arm && wide) {
        for (i = 0; i < 31u; ++i) e->arm.gpr[i] = linux_load_value(process, data + f.machine + 8u + i * 8u, 8);
        e->arm.sp = linux_load_value(process, data + f.machine + 256u, 8);
        e->arm.pc = linux_load_value(process, data + f.machine + 264u, 8);
        e->arm.pstate = (e->arm.pstate & ~UINT32_C(0xf0000000)) | (uint32_t)(linux_load_value(process, data + f.machine + 272u, 8) & UINT32_C(0xf0000000));
        if (linux_load_value(process, data + f.fpu, 4) == UINT32_C(0x46508001)) {
            e->arm.fpsr = (uint32_t)linux_load_value(process, data + f.fpu + 8u, 4);
            e->arm.fpcr = (uint32_t)linux_load_value(process, data + f.fpu + 12u, 4);
            memcpy(e->arm.v, data + f.fpu + 16u, 512u);
        }
    } else if (arm) {
        for (i = 0; i < 13u; ++i) e->arm.gpr[i] = linux_load_value(process, data + f.machine + 12u + i * 4u, 4);
        e->arm.sp = linux_load_value(process, data + f.machine + 64u, 4);
        e->arm.gpr[14] = linux_load_value(process, data + f.machine + 68u, 4);
        e->arm.pstate = (e->arm.pstate & ~UINT32_C(0xfe0ffe20)) | (uint32_t)(linux_load_value(process, data + f.machine + 76u, 4) & UINT32_C(0xfe0ffe20));
        e->mode = (e->arm.pstate & UINT32_C(0x20)) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        e->arm.pc = linux_load_value(process, data + f.machine + 72u, 4) & ~UINT64_C(1);
        if (linux_load_value(process, data + f.fpu, 4) == UINT32_C(0x56465001)) {
            const uint32_t control = (uint32_t)linux_load_value(process, data + f.fpu + 264u, 4);
            memcpy(e->arm.v, data + f.fpu + 8u, 256u);
            e->arm.fpsr = (e->arm.fpsr & ~UINT32_C(0xf800009f)) | (control & UINT32_C(0xf800009f));
            e->arm.fpcr = (e->arm.fpcr & ~UINT32_C(0x07f79f00)) | (control & UINT32_C(0x07f79f00));
        }
    } else {
        const uint64_t keep = UINT64_C(0xcd5); /* the arithmetic flags and DF */
        uint8_t fx[512];
        if (wide) {
            for (i = 0; i < 16u; ++i) e->x86.gpr[tux_registers64[i]] = linux_load_value(process, data + f.machine + i * 8u, 8);
            e->x86.ip = linux_load_value(process, data + f.machine + 128u, 8);
            e->x86.flags = (e->x86.flags & ~keep) | (linux_load_value(process, data + f.machine + 136u, 8) & keep);
            state = linux_load_value(process, data + f.machine + 184u, 8);
        } else {
            for (i = 0; i < 8u; ++i) e->x86.gpr[tux_registers32[i]] = linux_load_value(process, data + f.machine + 16u + i * 4u, 4);
            e->x86.ip = linux_load_value(process, data + f.machine + 56u, 4);
            e->x86.flags = (e->x86.flags & ~keep) | (linux_load_value(process, data + f.machine + 64u, 4) & keep);
            state = linux_load_value(process, data + f.machine + 76u, 4);
            if (state) state += 112u;
        }
#if XXEMUL_ENABLE_X86
        if (state && (!linux_guest_read(process, state, fx, sizeof(fx)) || !tux_avx_restore(process, state, fx))) {
            bsd_signal_end(process, 11u);
            return 0;
        }
#else
        (void)fx;
        (void)state;
#endif
        e->dos_context_transfer = 1u;
    }
    if (arm) e->arm_exclusive_size = 0u;
    freebsd_self(process)->sigmask = mask & ~TUX_NEVER(process);
    process->signal_return = 1; /* the registers are complete */
    return 0;
}

/* ---- processes and threads --------------------------------------------------- */

static uint64_t tux_clone(xxemul_linux_process *process, uint64_t flags, uint64_t stack, uint64_t parent_tid, uint64_t child_tid, uint64_t tls)
{
    xxemul *e = process->emulator;
    const int arm = e->arch == XXEMUL_ARCH_ARM, wide = process->is_64;
    freebsd_thread *self = freebsd_self(process), *thread = NULL;
    xxemul_linux_process *owner = process;
    uint64_t result, entry = 0, base = 0;
    unsigned i;
    if ((flags & 0x80000u) && e->arch == XXEMUL_ARCH_X86 && !wide && /* SETTLS: a struct user_desc */
        (!linux_guest_value(process, tls, 4u, &entry) || !linux_guest_value(process, tls + 4u, 4u, &base) || entry < 6u || entry > 8u)) return linux_error(LINUX_EINVAL);
    if (flags & 0x10000u) { /* THREAD */
        if ((flags & 0x900u) != 0x900u) return linux_error(LINUX_EINVAL); /* with VM and SIGHAND */
        for (i = 0; i < BSD_MAX_THREADS && thread == NULL; ++i)
            if (!process->threads[i].state) thread = &process->threads[i];
        if (thread == NULL) return linux_error(BSD_EAGAIN);
        memset(thread, 0, sizeof(*thread));
        freebsd_context_save(process, thread);
        if (e->arch != XXEMUL_ARCH_X86) freebsd_result_in(process, thread, 0); /* PC is past the call already */
        else {
            thread->x86.ip = netbsd_resume(process);
            thread->x86.gpr[XXEMUL_X86_RAX] = 0;
        }
        thread->sigmask = self->sigmask;
        if (TUX_MIPS(process)) thread->mips_sigmask_high = self->mips_sigmask_high;
        thread->tid = process->family->next_pid++;
        thread->deadline = BSD_FOREVER;
        thread->state = BSD_THREAD_READY;
        result = thread->tid;
    } else {
        if (flags & 0x800u) return linux_error(LINUX_EINVAL);
        result = bsd_fork(process, (flags & 0x4000u) != 0); /* VFORK. One with VM alone gets a copy of the memory. */
        if (result > UINT32_MAX) return result;
        owner = bsd_find(process, (uint32_t)result);
        thread = freebsd_self(owner);
    }
    if (stack) {
        if (arm) thread->arm.sp = stack;
        else if (e->arch == XXEMUL_ARCH_PPC) thread->ppc.gpr[1] = stack;
        else if (e->arch == XXEMUL_ARCH_RISCV) thread->riscv.x[2] = tux_riscv_register(wide, stack);
        else if (TUX_MIPS(process) && wide) thread->mips64.gpr[29] = stack;
        else if (TUX_MIPS(process)) thread->mips.gpr[29] = (uint32_t)stack;
        else thread->x86.gpr[XXEMUL_X86_RSP] = stack;
    }
    if (flags & 0x80000u) {
        if (arm) {
            thread->arm_pointer = tls;
            thread->arm_pointer_valid = 1u;
        } else if (e->arch == XXEMUL_ARCH_PPC) thread->ppc.gpr[wide ? 13 : 2] = tls;
        else if (e->arch == XXEMUL_ARCH_RISCV) thread->riscv.x[4] = tux_riscv_register(wide, tls);
        else if (TUX_MIPS(process)) thread->mips_thread_pointer = tls;
        else if (wide) thread->fs_base = tls;
        else thread->tls_base[entry - 6u] = base;
    }
    if (flags & 0x100000u) (void)linux_guest_store(process, parent_tid, 4u, result);  /* PARENT_SETTID */
    if (flags & 0x1000000u) (void)linux_guest_store(owner, child_tid, 4u, result);    /* CHILD_SETTID */
    thread->clear_tid = flags & 0x200000u ? child_tid : 0u;                           /* CHILD_CLEARTID */
    return result;
}

/* exit: only this thread; the last one ends the program. */
static uint64_t tux_exit(xxemul_linux_process *process, uint64_t code)
{
    freebsd_thread *self = freebsd_self(process);
    static const uint64_t none[8] = {0};
    unsigned i, count = 0;
    for (i = 0; i < BSD_MAX_THREADS; ++i) count += process->threads[i].state != 0;
    if (count <= 1u) {
        process->exited = 1;
        process->exit_code = (int)(code & 255u);
        process->emulator->halted = 1;
        return 0;
    }
    if (self->clear_tid && linux_guest_store(process, self->clear_tid, 4u, 0)) (void)freebsd_wake(process, self->clear_tid, 1u);
    return freebsd_extra(process, 431, none);
}

static uint64_t tux_waitid(xxemul_linux_process *process, const uint64_t *args)
{
    static const uint8_t none[144] = {0};
    const unsigned at = process->is_64 ? 16u : 12u;
    uint8_t info[128] = {0};
    unsigned events;
    uint32_t status = 0;
    uint64_t pid;
    int32_t which;
    if ((args[3] & ~UINT64_C(0xe100000f)) || !(args[3] & 0xeu)) return linux_error(LINUX_EINVAL);
    switch ((uint32_t)args[0]) {
        case 0: which = -1; break;
        case 1: which = (int32_t)(uint32_t)args[1]; if (which <= 0) return linux_error(LINUX_EINVAL); break;
        case 2: if ((int32_t)(uint32_t)args[1] < 0) return linux_error(LINUX_EINVAL); which = -(int32_t)(uint32_t)args[1]; if (which == -1) return linux_error(10); break;
        default: return linux_error(LINUX_EINVAL);
    }
    events = (args[3] & 4u ? BSD_WAIT_ENDED : 0u) | (args[3] & 2u ? BSD_WAIT_STOPPED : 0u) | (args[3] & 8u ? BSD_WAIT_CONTINUED : 0u);
    pid = bsd_wait_for(process, which, events, (args[3] & 1u) != 0, (args[3] & 0x1000000u) != 0, &status);
    if (pid > UINT32_MAX || freebsd_self(process)->state == BSD_THREAD_WAITING) return pid;
    if (pid) {
        linux_put_value(process, info, 0, BSD_SIGCHLD(process), 4);
        const int goes_on = status == 0xffffu, stopped = (status & 255u) == 127u;
        linux_put_value(process, info, TUX_MIPS(process) ? 4u : 8u, goes_on ? 6 : stopped ? 5 : status & 127u ? 2 : 1, 4); /* CLD_CONTINUED, CLD_STOPPED, CLD_KILLED, CLD_EXITED */
        linux_put_value(process, info, at, pid, 4);
        linux_put_value(process, info, at + 4u, 1000, 4);
        linux_put_value(process, info, at + 8u, goes_on ? BSD_SIGCONT(process) : stopped || !(status & 127u) ? status >> 8 : status & 127u, 4);
    }
    if (args[2] && !linux_guest_write(process, args[2], info, sizeof(info))) return linux_error(LINUX_EFAULT);
    if (args[4] && !linux_guest_write(process, args[4], none, bsd_usage_size(process))) return linux_error(LINUX_EFAULT);
    return 0;
}

/* tkill and tgkill */
static uint64_t tux_thread_kill(xxemul_linux_process *process, uint64_t tid, uint64_t sig)
{
    freebsd_thread *thread = freebsd_find_thread(process, tid);
    if ((uint32_t)sig > 64u || (int32_t)(uint32_t)tid <= 0) return linux_error(LINUX_EINVAL);
    if ((uint32_t)sig >= LINUX_NSIG) return 0;
    return thread != NULL ? freebsd_signal(process, thread, (uint32_t)sig) : bsd_kill(process, tid, sig);
}

/* Wakes who waits for the same word of shared memory in another process. */
static uint64_t tux_wake_others(xxemul_linux_process *process, uint64_t address, uint64_t limit)
{
    const linux_map *map = linux_find_map(process, address);
    uint64_t count = 0;
    unsigned i, k;
    if (map == NULL || !map->shared) return 0;
    for (i = 0; i < process->family->count; ++i) {
        xxemul_linux_process *member = process->family->member[i];
        if (member == process || member->exited) continue;
        for (k = 0; k < BSD_MAX_THREADS && count < limit; ++k) {
            freebsd_thread *thread = &member->threads[k];
            const linux_map *other;
            if (thread->state != BSD_THREAD_WAITING || thread->channel < LINUX_PAGE) continue;
            other = linux_find_map(member, thread->channel);
            if (other == NULL || !other->shared || other->fd != map->fd || other->generation != map->generation ||
                thread->channel - other->base + other->file_offset != address - map->base + map->file_offset) continue;
            freebsd_ready(member, thread, 0);
            ++process->family->changes;
            ++count;
        }
    }
    return count;
}

static uint64_t tux_futex(xxemul_linux_process *process, const uint64_t *args)
{
    uint64_t call[7], result;
    if (args[0] < LINUX_PAGE) return linux_error(LINUX_EFAULT); /* the numbers of other waits */
    if (args[0] & 3u) return linux_error(LINUX_EINVAL);
    memcpy(call, args, 5u * sizeof(call[0]));
    call[5] = args[3];
    call[6] = args[5];
    if ((args[1] & 0x7fu) == 3u || (args[1] & 0x7fu) == 4u) { /* REQUEUE, CMP_REQUEUE */
        if (args[4] < LINUX_PAGE) return linux_error(LINUX_EFAULT);
        if (args[4] & 3u) return linux_error(LINUX_EINVAL);
    }
    result = netbsd_futex(process, call);
    if (((args[1] & 0x7fu) == 1u || (args[1] & 0x7fu) == 10u) && !(args[1] & 0x80u) && result < (uint32_t)args[2]) /* not PRIVATE */
        result += tux_wake_others(process, args[0], (uint32_t)args[2] - result);
    return result;
}

/* ---- the system ---------------------------------------------------------------- */

static int tux_clock(uint64_t id) /* 1 wall clock, 0 since the start, -1 unknown */
{
    id = (uint32_t)id;
    if (id == 0 || id == 5 || id == 8 || id == 11) return 1;
    return id <= 9u || id >= UINT32_C(0x80000000) ? 0 : -1;
}

static uint64_t tux_uname(xxemul_linux_process *process, uint64_t address)
{
    const int arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    const char *text[6];
    char data[390];
    unsigned i;
    text[0] = "Linux";
    text[1] = "localhost";
    text[2] = "6.12.0";
    text[3] = "#1 SMP";
    if (process->emulator->arch == XXEMUL_ARCH_PPC)
        text[4] = process->is_64 ? (process->big_endian ? "ppc64" : "ppc64le") : "ppc";
    else if (process->emulator->arch == XXEMUL_ARCH_RISCV) text[4] = process->is_64 ? "riscv64" : "riscv32";
    else if (TUX_MIPS(process)) text[4] = process->is_64 ? "mips64" : "mips";
    else text[4] = arm ? process->is_64 ? "aarch64" : "armv7l" : process->is_64 ? "x86_64" : "i686";
    text[5] = "(none)";
    memset(data, 0, sizeof(data));
    for (i = 0; i < 6u; ++i) memcpy(data + i * 65u, text[i], strlen(text[i]));
    return linux_guest_write(process, address, data, sizeof(data)) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t tux_sysinfo(xxemul_linux_process *process, uint64_t address)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    uint8_t data[112];
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, freebsd_now(process) / 1000000000u, width);
    linux_put_value(process, data, 4u * width, UINT32_C(0x40000000), width);
    linux_put_value(process, data, 5u * width, UINT32_C(0x30000000), width);
    linux_put_value(process, data, 10u * width, process->family->count, 2);
    linux_put_value(process, data, process->is_64 ? 104 : 52, 1, 4);
    return linux_guest_write(process, address, data, process->is_64 ? 112u : 64u) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t tux_limit(uint64_t which)
{
    return which == 7u ? LINUX_MAX_FDS : which == 3u ? 1024u * 1024u : which == 6u ? BSD_MAX_PROCESSES : which == 4u ? 0u : UINT64_MAX;
}

static uint64_t tux_prctl(xxemul_linux_process *process, const uint64_t *args)
{
    char name[16] = {0};
    const char *program;
    switch ((uint32_t)args[0]) {
        case 1: case 4: case 15: case 38: return 0;           /* SET_PDEATHSIG, SET_DUMPABLE, SET_NAME, SET_NO_NEW_PRIVS */
        case 3: return 1;                                     /* GET_DUMPABLE */
        case 16:
            program = strrchr(process->self_path, '/');
            program = program != NULL ? program + 1 : process->self_path;
            memcpy(name, program, strlen(program) < 15u ? strlen(program) : 15u);
            return linux_guest_write(process, args[1], name, sizeof(name)) ? 0 : linux_error(LINUX_EFAULT);
        case 36: process->reaper = args[1] != 0; return 0;    /* SET_CHILD_SUBREAPER */
        case 37: return linux_guest_store(process, args[1], 4u, (uint64_t)process->reaper) ? 0 : linux_error(LINUX_EFAULT);
        default: return linux_error(LINUX_EINVAL);
    }
}

/* The calls of the 32-bit systems that x86-64 does not have, or not with these
 * arguments. Returns 0 when `number` is none of them. */
static int tux_narrow(xxemul_linux_process *process, uint32_t number, uint64_t *args, uint64_t *result)
{
    const int arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    const unsigned pair = arm ? 1u : 0u; /* ARM begins a pair at an even register */
    const uint64_t here = TUX_HERE;
    const int fd = (int)(int32_t)args[0];
    uint64_t value;
    switch (number) {
        case 7: /* waitpid */
            if (arm) return 0;
            args[3] = 0;
            *result = bsd_wait4(process, args);
            return 1;
        case 19: *result = tux_seek(process, fd, (int32_t)(uint32_t)args[1], args[2]); return 1;
        case 90: case 192: /* mmap with its arguments in memory, mmap2 with pages */
            if (number == 90 && (arm || !linux_guest_value(process, args[0], 4u, &value))) {
                *result = linux_error(arm ? LINUX_ENOSYS : LINUX_EFAULT);
                return 1;
            }
            if (number == 90) {
                const uint64_t from = args[0];
                unsigned i;
                for (i = 0; i < 6u; ++i)
                    if (!linux_guest_value(process, from + i * 4u, 4u, &args[i])) {
                        *result = linux_error(LINUX_EFAULT);
                        return 1;
                    }
            } else args[5] *= LINUX_PAGE;
            *result = tux_mmap(process, args[0], args[1], args[3], args[4], args[5]);
            return 1;
        case 99: case 100: *result = tux_statfs_of(process, number == 99, args[0], args[1], 0); return 1;
        case 266: case 267: case 268: case 269: /* statfs64, fstatfs64: name, size, result */
            if (arm ? number > 267 : number < 268) return 0;
            *result = tux_statfs_of(process, number == (arm ? 266u : 268u), args[0], args[2], 1);
            return 1;
        case 102: if (arm) return 0; *result = linux_socketcall(process, args[0], args[1]); return 1;
        case 106: case 107: *result = tux_stat(process, here, args[0], number == 107 ? 0x100u : 0, args[1], 1); return 1;
        case 108: *result = tux_fstat(process, fd, args[1], 1); return 1;
        case 119: *result = tux_sigreturn(process, 0); return 1;
        case 140: /* _llseek(fd, high, low, result *, from) */
            value = tux_seek(process, fd, (int64_t)(args[1] << 32 | args[2]), args[4]);
            *result = value >= (uint64_t)-(int64_t)4095 ? value : linux_guest_store(process, args[3], 8u, value) ? 0 : linux_error(LINUX_EFAULT);
            return 1;
        case 180: *result = linux_pread(process, fd, args[1], args[2], args[3 + pair] | args[4 + pair] << 32); return 1;
        case 181: *result = linux_file_write(process, fd, args[1], args[2], args[3 + pair] | args[4 + pair] << 32, 0); return 1;
        case 193: *result = tux_truncate(process, args[0], args[1 + pair] | args[2 + pair] << 32); return 1;
        case 194: *result = netbsd_truncate(process, fd, args[1 + pair] | args[2 + pair] << 32); return 1;
        case 221: *result = tux_fcntl(process, fd, args[1], args[2], 1); return 1; /* fcntl64 */
        case 243: /* set_thread_area */
            if (arm) return 0;
            *result = linux_dispatch_i386(process, number);
            return 1;
        case 250: case 270: case 272: /* fadvise64: arm_fadvise64_64 270, i386 250 and 272 */
            if (arm != (number == 270)) return 0;
            *result = 0;
            return 1;
        default: return 0;
    }
}

#include "xxemul_linux_events.inc"

static uint64_t tux_dispatch(xxemul_linux_process *process, uint32_t number)
{
    xxemul *cpu = process->emulator;
    freebsd_thread *self = freebsd_self(process);
    const int wide = process->is_64, arm = cpu->arch == XXEMUL_ARCH_ARM;
    const uint64_t here = TUX_HERE;
    uint64_t args[8] = {0}, call[6] = {0}, value, deadline;
    uint32_t service = number;
    unsigned index, count = 6;
    int fd, got;
    self->plain_error = 0;
    self->sigwait = 0;
    process->wide_time = 0;
    if (self->mask_saved) { /* sigsuspend ended without a handler */
        self->sigmask = self->saved_mask;
        self->mask_saved = 0;
    }
    if (TUX_MIPS(process)) {
        service = wide ? TUX_FIND(tux_mips64, number) : TUX_FIND(tux_mips32, number);
        if (!wide && service == UINT32_MAX && number >= 4400u) {
            service = TUX_FIND(tux_time64, number - 4000u);
            process->wide_time = service != UINT32_MAX;
        }
        if (service == UINT32_MAX) return wide ? linux_dispatch_mips64(process, number) : linux_dispatch_mips32(process, number);
        /* o32 arguments beyond a3 are on the caller's stack. */
        if (!wide) count = service == 202 ? 6u : service == 56 || service == 247 ? 5u : 4u;
    }
    for (index = 0; index < count; ++index) args[index] = linux_arg(process, index);
    if (process->argument_fault) return linux_error(LINUX_EFAULT);
    if (TUX_MIPS(process)) {
        if (number == 4007u) args[3] = 0; /* waitpid */
        if (service == 22u) { /* pipe returns two descriptors in v0 and v1 */
            uint64_t writer;
            value = bsd_pipe(process, 0, &writer);
            if (value <= UINT32_MAX) {
                if (wide) cpu->mips64.gpr[3] = writer;
                else cpu->mips.gpr[3] = (uint32_t)writer;
            }
            return value;
        }
        if (service == 293u && (args[1] & 0x80u)) args[1] = (args[1] & ~UINT64_C(0x80)) | 0x800u; /* O_NONBLOCK */
    } else if (cpu->arch == XXEMUL_ARCH_RISCV) {
        service = TUX_FIND(tux_arm64, number); /* asm-generic */
        if (!wide) {
            if (number == 222u) args[5] *= LINUX_PAGE; /* mmap2 */
            if (number == 62u && tux_narrow(process, 140u, args, &value)) return value; /* llseek */
            if (service == UINT32_MAX) service = TUX_FIND(tux_time64, number);
            process->wide_time = number >= 403u && number <= 423u;
        }
        if (service == UINT32_MAX && number >= 424u && number < 512u) service = number;
    } else if (cpu->arch == XXEMUL_ARCH_PPC) {
        if (!wide && (number == 19u || number == 140u || number == 192u) && tux_narrow(process, number, args, &value)) return value;
        if (number == 7u) args[3] = 0; /* waitpid */
        service = TUX_FIND(tux_ppc, number);
        if (!wide && service == UINT32_MAX) {
            service = TUX_FIND(tux_time64, number);
            process->wide_time = service != UINT32_MAX;
        }
    } else if (!wide) {
        if (tux_narrow(process, number, args, &value)) return value;
        service = TUX_FIND(tux_i386, number);
        if (service == UINT32_MAX || (arm && (number == 217u || number == 220u))) service = arm ? TUX_FIND(tux_arm, number) : TUX_FIND(tux_i386_high, number);
        if (service == UINT32_MAX) {
            service = TUX_FIND(tux_time64, number);
            process->wide_time = service != UINT32_MAX;
        }
        if (service == UINT32_MAX && number >= 424u && number < 512u) service = number;
        if (service == UINT32_MAX && arm && number >= 0xf0000u) return linux_dispatch_arm32(process, number);
    } else if (arm) {
        service = TUX_FIND(tux_arm64, number);
        if (service == UINT32_MAX && number >= 424u && number < 512u) service = number;
    }
    if (service == UINT32_MAX) {
        if (process->syscall_stats_enabled) fprintf(stderr, "linux: system call %u is not there\n", number);
        return linux_error(LINUX_ENOSYS);
    }
    fd = (int)(int32_t)args[0];
    switch (service) {
        case 53: return bsd_local_pair(process, args);
        case 213: case 232: case 233: case 253: case 254: case 255: case 281: case 282:
        case 283: case 284: case 286: case 287: case 289: case 290: case 291: case 294: case 309: case 441:
            return tux_event_call(process, service, args);
        case 0: return bsd_read(process, fd, args[1], args[2], 0);
        case 1: return bsd_write(process, fd, args[1], args[2], 0);
        case 19: return bsd_read(process, fd, args[1], args[2], 1);
        case 20: return bsd_write(process, fd, args[1], args[2], 1);
        case 17: return linux_pread(process, fd, args[1], args[2], args[3]);
        case 18: return linux_file_write(process, fd, args[1], args[2], args[3], 0);
        case 295: case 296: return openbsd_vector_at(process, fd, args, service == 296);
        case 2: return tux_open(process, here, args[0], args[1]);
        case 85: return tux_open(process, here, args[0], 0x241);      /* creat */
        case 257: return tux_open(process, args[0], args[1], args[2]);
        case 3: return linux_close(process, fd);
        case 4: case 6: return tux_stat(process, here, args[0], service == 6 ? 0x100u : 0, args[1], 0);
        case 5: return tux_fstat(process, fd, args[1], 0);
        case 262: return tux_stat(process, args[0], args[1], args[3], args[2], 0);
        case 332: return tux_statx(process, args);
        case 137: case 138: return tux_statfs_of(process, service == 137, args[0], args[1], 0);
        case 8: return tux_seek(process, fd, (int64_t)args[1], args[2]);
        case 9: return tux_mmap(process, args[0], args[1], args[3], args[4], args[5]);
        case 11: return openbsd_munmap(process, args[0], args[1]);
        case 12: return linux_brk(process, args[0]);
        case 25: return tux_mremap(process, args[0], args[1], args[2], args[3]);
        case 10: case 26: case 28: case 149: case 150: case 151: case 152: case 221: /* protection, msync, madvise, mlock, fadvise */
        case 73: case 141: case 162: case 273:                                       /* flock, setpriority, sync, the robust list */
            return 0;
        case 91: { /* fchmod */
            linux_file *file = linux_fd(process, fd);
            if (linux_stdio(process, fd) >= 0) return 0;
            if (!file || !file->open) return linux_error(LINUX_EBADF);
            if (file->host_path[0]) return bsd_set_mode(process, file->host_path, args[1]);
            if (file->pipe == TUX_FIFO) tux_fifo_chmod(process, file->inode_hash, (unsigned)args[1]);
            else file->detached_mode = 010000u | ((unsigned)args[1] & 07777u);
            return 0;
        }
        case 74: case 75: case 93: /* fsync, fdatasync, fchown */
            return linux_stdio(process, fd) >= 0 || linux_fd(process, fd) != NULL ? 0 : linux_error(LINUX_EBADF);
        case 16: return tux_ioctl(process, fd, args[1], args[2]);
        case 72: return tux_fcntl(process, fd, args[1], args[2], 0);
        case 21: return freebsd_extra(process, 33, args);
        case 269: case 439: return freebsd_extra(process, 489, args);
        case 22: return tux_pipe(process, args[0], 0);
        case 293: return tux_pipe(process, args[0], args[1]);
        case 32: return linux_dup(process, fd, -1, 0, 0);
        case 33: return linux_dup(process, fd, (int)(int32_t)args[1], 2, 0);
        case 292:
            value = linux_dup(process, fd, (int)(int32_t)args[1], 3, args[2]);
            if (value < LINUX_MAX_FDS) process->fd_cloexec[value] = (args[2] & 0x80000u) != 0;
            return value;
        case 436: return freebsd_extra(process, 575, args);                          /* close_range */
        case 76: return tux_truncate(process, args[0], args[1]);
        case 77: return netbsd_truncate(process, fd, args[1]);
        case 79: {                                                                   /* getcwd returns the length */
            char folder[1100];
            value = bsd_folder(process, folder) + 1u;
            if (args[1] < value) return linux_error(args[1] ? 34 : LINUX_EINVAL);
            return linux_guest_write(process, args[0], folder, (size_t)value) ? value : linux_error(LINUX_EFAULT);
        }
        case 80: return freebsd_extra(process, 12, args);
        case 81: return freebsd_extra(process, 13, args);
        case 82: return freebsd_extra(process, 128, args);
        case 264: case 316:
            if (service == 316 && args[4]) return linux_error(LINUX_EINVAL);
            return freebsd_extra(process, 501, args);
        case 83: return freebsd_extra(process, 136, args);
        case 258: return freebsd_extra(process, 496, args);
        case 84: return freebsd_extra(process, 137, args);
        case 87: return freebsd_extra(process, 10, args);
        case 263:
            memcpy(call, args, 2u * sizeof(call[0]));
            call[2] = args[2] & 0x200u ? 0x800u : 0u;                                /* REMOVEDIR */
            return freebsd_extra(process, 503, call);
        case 90: return freebsd_extra(process, 15, args);
        case 92: case 94: return freebsd_extra(process, 16, args);
        case 268: return freebsd_extra(process, 490, args);
        case 260: return freebsd_extra(process, 491, args);
        case 235: return args[0] ? tux_utimes(process, here, args[0], args[1], 1000u, 0) : linux_error(LINUX_EFAULT);
        case 280: return tux_utimes(process, args[0], args[1], args[2], 1u, (args[3] & 0x100u) != 0);         /* without a name, the descriptor */
        case 132: return args[0] ? tux_utimes(process, here, args[0], args[1], 0u, 0) : linux_error(LINUX_EFAULT);
        case 86: /* Linux link, unlike BSD link, does not follow a final symlink. */
            call[0] = call[2] = here;
            call[1] = args[0];
            call[3] = args[1];
            call[4] = 0;
            return bsd_create_link(process, 495, call);
        case 265: return bsd_create_link(process, 495, args);
        case 88: case 266: return bsd_create_link(process, service == 88 ? 57 : 502, args);
        case 133: return tux_mkfifo(process, here, args[0], (unsigned)args[1]);
        case 259: return tux_mkfifo(process, args[0], args[1], (unsigned)args[2]);
        case 89: return tux_readlink(process, here, args[0], args[1], args[2]);
        case 267: return tux_readlink(process, args[0], args[1], args[2], args[3]);
        case 95: /* umask */
            value = process->bsd_umask ^ 022u;
            process->bsd_umask = ((unsigned)args[0] & 0777u) ^ 022u;
            return value;
        case 217: return freebsd_getdirentries(process, fd, args[1], args[2], 0);
        case 319:
            value = linux_open(process, "", 0, 1);
            if (value < LINUX_MAX_FDS) process->fd_cloexec[value] = args[1] & 1u;
            return value;
        case 7: case 271:
            if (service == 7) deadline = (int32_t)args[2] < 0 ? BSD_FOREVER : freebsd_after(freebsd_now(process), (uint64_t)(uint32_t)args[2] * 1000000u);
            else {
                value = netbsd_deadline(process, args[2], 0, 0, &deadline);
                if (value) return value;
                if (args[3]) {
                    if (!tux_read_mask(process, args[3], &value)) return linux_error(LINUX_EFAULT);
                    if (netbsd_wait_mask(process, value & ~TUX_NEVER(process))) return linux_error(BSD_EINTR);
                }
            }
            return netbsd_wait_done(process, netbsd_poll(process, args[0], args[1], deadline));
        case 23: case 270:
            deadline = BSD_FOREVER;
            if (service == 23 && args[4]) {
                got = netbsd_get_timeval(process, args[4], &value);
                if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
                deadline = freebsd_after(freebsd_now(process), value);
            } else if (service == 270) {
                value = netbsd_deadline(process, args[4], 0, 0, &deadline);
                if (value) return value;
                if (args[5]) { /* { the set, its size } */
                    if (!linux_guest_value(process, args[5], wide ? 8u : 4u, &value)) return linux_error(LINUX_EFAULT);
                    if (value) {
                        if (!tux_read_mask(process, value, &value)) return linux_error(LINUX_EFAULT);
                        if (netbsd_wait_mask(process, value & ~TUX_NEVER(process))) return linux_error(BSD_EINTR);
                    }
                }
            }
            value = netbsd_wait_done(process, netbsd_select(process, args, deadline));
            if (wide && value <= UINT32_MAX && self->state != BSD_THREAD_WAITING && ((args[0] + 31u) / 32u & 1u) && args[0] <= 65536u)
                for (index = 1; index < 4u; ++index) /* the sets are of 64-bit words */
                    if (args[index]) (void)linux_guest_store(process, args[index] + (args[0] + 31u) / 32u * 4u, 4u, 0);
            return value;
        case 57: return bsd_fork(process, 0);
        case 58: return bsd_fork(process, 1);
        case 56:
            if (wide && cpu->arch == XXEMUL_ARCH_X86) return tux_clone(process, args[0], args[1], args[2], args[3], args[4]);
            return tux_clone(process, args[0], args[1], args[2], args[4], args[3]);
        case 59: return netbsd_execve(process, args[0], args[1], args[2]);
        case 322: return bsd_execve(process, 1, args[1], args[2], args[3], args[4]);
        case 60: return tux_exit(process, args[0]);
        case 231:
            process->exited = 1;
            process->exit_code = (int)(args[0] & 255u);
            cpu->halted = 1;
            return 0;
        case 61: return bsd_wait4(process, args);
        case 247: return tux_waitid(process, args);
        case 39: return process->pid;
        case 110: return process->parent;
        case 111: return process->group;
        case 109: return bsd_setpgid(process, args[0], args[1]);
        case 121: case 124: return bsd_group_of(process, args[0], service == 124);
        case 112: return bsd_setsid(process);
        case 186: return self->tid;
        case 218: self->clear_tid = args[0]; return self->tid;
        case 62: return (uint32_t)args[1] == 64u ? 0 : bsd_kill(process, args[0], args[1]);
        case 200: return tux_thread_kill(process, args[0], args[1]);
        case 234: return tux_thread_kill(process, args[1], args[2]);
        case 13: return args[3] == tux_mask_size(process) ? tux_sigaction(process, args) : linux_error(LINUX_EINVAL);
        case 14: return tux_sigprocmask(process, args);
        case 15: return tux_sigreturn(process, 1);
        case 127:
            if (args[1] != tux_mask_size(process)) return linux_error(LINUX_EINVAL);
            if (TUX_MIPS(process) && !linux_guest_store(process, args[0] + 8u, 8u, 0)) return linux_error(LINUX_EFAULT);
            return linux_guest_store(process, args[0], 8u, tux_mask_words(process, (self->pending | process->bsd_pending) >> 1)) ? 0 : linux_error(LINUX_EFAULT);
        case 128: return tux_sigwait(process, args);
        case 130: case 34:                                                           /* rt_sigsuspend, pause */
            if (service == 130) {
                if (!tux_read_mask(process, args[0], &value)) return linux_error(LINUX_EFAULT);
                if (netbsd_wait_mask(process, value & ~TUX_NEVER(process))) return linux_error(BSD_EINTR);
            }
            return freebsd_wait(process, BSD_SLEEP_CHANNEL, BSD_FOREVER, BSD_EINTR, 0);
        case 131: return tux_sigaltstack(process, args[0], args[1]);
        case 202: return tux_futex(process, args);
        case 24: return freebsd_extra(process, 331, args);
        case 204:
            if (args[1] < 8u) return linux_error(LINUX_EINVAL);
            return linux_guest_store(process, args[2], 8u, 1u) ? 8 : linux_error(LINUX_EFAULT);
        case 35: return freebsd_extra(process, 240, args);
        case 230:
            got = tux_clock(args[0]);
            if (got < 0) return linux_error(LINUX_EINVAL);
            args[0] = got ? 0u : 4u;
            return freebsd_extra(process, 244, args);
        case 228: case 229:
            got = tux_clock(args[0]);
            if (got < 0) return linux_error(LINUX_EINVAL);
            value = service == 229 ? 1u : freebsd_now(process) + (got ? freebsd_epoch(process) * 1000000000u : 0u);
            return (service == 229 && !args[1]) || freebsd_put_time(process, args[1], value, 1u) ? 0 : linux_error(LINUX_EFAULT);
        case 96: return freebsd_extra(process, 116, args);
        case 201:
            value = freebsd_epoch(process) + freebsd_now(process) / 1000000000u;
            return !args[0] || linux_guest_store(process, args[0], wide ? 8u : 4u, value) ? value : linux_error(LINUX_EFAULT);
        case 100: {                                                                  /* times: in hundredths; only the time that has passed */
            uint8_t none[32] = {0};
            if (args[0] && !linux_guest_write(process, args[0], none, wide ? 32u : 16u)) return linux_error(LINUX_EFAULT);
            return freebsd_now(process) / 10000000u;
        }
        case 98: {
            uint8_t none[144] = {0};
            return linux_guest_write(process, args[1], none, bsd_usage_size(process)) ? 0 : linux_error(LINUX_EFAULT);
        }
        case 38: return netbsd_timer(process, args[0], args[1], args[2]);
        case 36: return netbsd_timer(process, args[0], 0, args[1]);
        case 37:                                                                     /* alarm: the seconds that were left */
            deadline = freebsd_now(process);
            value = process->bsd_alarm > deadline ? (process->bsd_alarm - deadline + 999999999u) / 1000000000u : 0u;
            process->bsd_alarm = (uint32_t)args[0] ? freebsd_after(deadline, (uint64_t)(uint32_t)args[0] * 1000000000u) : 0u;
            process->bsd_alarm_period = 0;
            return value;
        case 63: return tux_uname(process, args[0]);
        case 99: return tux_sysinfo(process, args[0]);
        case 102: case 104: case 107: case 108: return 1000;
        case 105: return freebsd_extra(process, 23, args);
        case 106: return freebsd_extra(process, 181, args);
        case 113: return freebsd_extra(process, 126, args);
        case 114: return freebsd_extra(process, 127, args);
        case 117: return freebsd_extra(process, 311, args);
        case 119: return freebsd_extra(process, 312, args);
        case 118: case 120: return freebsd_extra(process, 360, args);
        case 115: return freebsd_extra(process, 79, args);
        case 116: return linux_error(LINUX_EPERM);
        case 140: return 20;                                                         /* getpriority: 20 - nice */
        case 157: return tux_prctl(process, args);
        case 158: return linux_dispatch_amd64(process, 158);
        case 97:
            if (args[0] > 15u) return linux_error(LINUX_EINVAL);
            value = tux_limit(args[0]);
            return linux_guest_store(process, args[1], wide ? 8u : 4u, value) && linux_guest_store(process, args[1] + (wide ? 8u : 4u), wide ? 8u : 4u, value) ? 0 : linux_error(LINUX_EFAULT);
        case 160: return args[0] > 15u ? linux_error(LINUX_EINVAL) : 0;
        case 302:                                                                    /* prlimit64 */
            if (args[1] > 15u) return linux_error(LINUX_EINVAL);
            if ((uint32_t)args[0] && bsd_find(process, (uint32_t)args[0]) == NULL) return linux_error(BSD_ESRCH);
            value = tux_limit(args[1]);
            return !args[3] || (linux_guest_store(process, args[3], 8u, value) && linux_guest_store(process, args[3] + 8u, 8u, value)) ? 0 : linux_error(LINUX_EFAULT);
        case 318:
            if (args[1] > 65536u) args[1] = 65536u;                                  /* fewer than asked for */
            return freebsd_extra(process, 563, args);
        case 41:
            value = linux_sys_socket(process, args[0], args[1], args[2]);
            if (value < LINUX_MAX_FDS) process->fd_cloexec[value] = (args[1] & 0x80000u) != 0;
            return value;
        case 42: return linux_sys_connect(process, fd, args[1], args[2]);
        case 43: case 288:
            bsd_socket_begin(process);
            value = bsd_socket_wait(process, fd, 0, linux_sys_accept(process, fd, args[1], args[2], service == 288 ? args[3] : 0u));
            if (value < LINUX_MAX_FDS && self->state != BSD_THREAD_WAITING) process->fd_cloexec[value] = service == 288 && (args[3] & 0x80000u);
            return value;
        case 44: case 45: case 48: {
            linux_file *file = linux_fd(process, fd);
            if (service == 48) return file && BSD_LOCAL_FILE(file) ? bsd_local_shutdown(process, file, args[1]) : linux_sys_shutdown(process, fd, args[1]);
            bsd_socket_begin(process);
            if (file && BSD_LOCAL_FILE(file)) {
                if (file->kind >= BSD_PTY_MASTER) return linux_error(88); /* ENOTSOCK */
                return bsd_local_io(process, file, service == 44, args[1], args[2], (unsigned)args[3]);
            }
            if (arm && !wide && (number == 289u || number == 291u)) args[4] = args[5] = 0; /* send, recv */
            if (service == 44) return linux_sys_sendto(process, fd, args[1], args[2], args[4], args[5]);
            return bsd_socket_wait(process, fd, args[3] & 0x40u ? 0x80u : 0u, linux_sys_recvfrom(process, fd, args[1], args[2], args[4], args[5]));
        }
        case 49: return linux_sys_bind(process, fd, args[1], args[2]);
        case 50: return linux_sys_listen(process, fd, args[1]);
        case 51: return linux_sys_getsockname(process, fd, args[1], args[2], 0);
        case 52: return linux_sys_getsockname(process, fd, args[1], args[2], 1);
        case 54: return linux_sys_setsockopt(process, fd);
        case 55: return linux_sys_getsockopt(process, fd, args[3], args[4]);
        default:
            if (process->syscall_stats_enabled) fprintf(stderr, "linux: system call %u is not there\n", number);
            return linux_error(LINUX_ENOSYS);
    }
}
